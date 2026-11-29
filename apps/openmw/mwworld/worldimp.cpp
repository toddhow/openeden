#include "worldimp.hpp"

#include <SDL_events.h>

#include <array>
#include <charconv>
#include <cstdlib>
#include <vector>

#include <MyGUI_TextIterator.h>

#include <Jolt/Jolt.h>

#include <Jolt/Geometry/AABox.h>
#include <Jolt/Geometry/RayAABox.h>

#include <components/animation/transform.hpp>
#include <components/debug/debuglog.hpp>
#include <components/esm3/cellref.hpp>
#include <components/esm3/esmreader.hpp>
#include <components/esm3/esmwriter.hpp>
#include <components/esm3/loadclas.hpp>
#include <components/esm3/loadcrea.hpp>
#include <components/esm3/loadench.hpp>
#include <components/esm3/loadgmst.hpp>
#include <components/esm3/loadlevlist.hpp>
#include <components/esm3/loadmgef.hpp>
#include <components/esm3/loadregn.hpp>
#include <components/esm3/loadstat.hpp>
#include <components/esm4/loadcell.hpp>
#include <components/esm4/loaddoor.hpp>
#include <components/esm4/loadstat.hpp>
#include <components/esm4/loadwrld.hpp>
#include <components/fallback/fallback.hpp>
#include <components/mwanimation/object.hpp>
#include <components/vsgutil/computetransform.hpp>

#include <components/misc/convert.hpp>
#include <components/misc/loadtrace.hpp>
#include <components/misc/mathutil.hpp>
#include <components/misc/pathhelpers.hpp>
#include <components/misc/resourcehelpers.hpp>
#include <components/misc/rng.hpp>

#include <components/files/collections.hpp>

#include <components/resource/physicsshape.hpp>
#include <components/resource/resourcesystem.hpp>

#include "../mwrender/unpausedclock.hpp"
#include "defaultglobals.hpp"
#include "neutraldialogue.hpp"
#include "neutralimagespace.hpp"
#include "neutralmusicdriver.hpp"
#include "neutralnavigation.hpp"
#include "neutralnavthreads.hpp"
#include "neutralphysicswater.hpp"
#include "neutralpick.hpp"
#include "neutralplayername.hpp"
#include "neutralprojectiles.hpp"
#include "neutralrotation.hpp"
#include "neutralscenespeech.hpp"
#include "neutralstore.hpp"
#include <components/detournavigator/agentbounds.hpp>
#include <components/detournavigator/debug.hpp>
#include <components/detournavigator/navigator.hpp>
#include <components/detournavigator/navigatorutils.hpp>
#include <components/detournavigator/settings.hpp>
#include <components/detournavigator/stats.hpp>
#include <components/detournavigator/updateguard.hpp>

#include <components/files/conversion.hpp>
#include <components/loadinglistener/loadinglistener.hpp>

#include <components/render/probebake.hpp>
#include <components/settings/values.hpp>

#include "../mwbase/environment.hpp"
#include "../mwbase/extensionmanager.hpp"
#include "../mwbase/inputmanager.hpp"
#include "../mwbase/luamanager.hpp"
#include "../mwbase/mechanicsmanager.hpp"
#include "../mwbase/scriptmanager.hpp"
#include "../mwbase/soundmanager.hpp"
#include "../mwbase/statemanager.hpp"
#include "../mwbase/windowmanager.hpp"
#include <components/havokpack/talkgesture.hpp>

#include "../mwinput/actions.hpp"

#include "../mwmechanics/actorutil.hpp"
#include "../mwmechanics/aiavoiddoor.hpp" //Used to tell actors to avoid doors
#include "../mwmechanics/combat.hpp"
#include "../mwmechanics/creaturestats.hpp"
#include "../mwmechanics/levelledlist.hpp"
#include "../mwmechanics/movement.hpp"
#include "../mwmechanics/npcstats.hpp"
#include "../mwmechanics/spellcasting.hpp"
#include "../mwmechanics/spellutil.hpp"
#include "../mwmechanics/summoning.hpp"

#include <components/havokpack/clipevents.hpp>

#include "../mwrender/camera.hpp"
#include "../mwrender/rendermanager.hpp"
#include "../mwrender/skyrimragdollmap.hpp"

#include "../mwscript/globalscripts.hpp"

#include "../mwphysics/actor.hpp"
#include "../mwphysics/joltlayers.hpp"
#include "../mwphysics/neutralmover.hpp"
#include "../mwphysics/neutralplayerhealth.hpp"
#include "../mwphysics/object.hpp"
#include "../mwphysics/physicssystem.hpp"

#include "../mwsound/constants.hpp"
#include "../mwsound/sound.hpp"
#include "../mwstate/changecell.hpp"
#include "../mwstate/loading.hpp"

#include "actionteleport.hpp"
#include "cellstore.hpp"
#include "class.hpp"
#include "containerstore.hpp"
#include "datetimemanager.hpp"
#include "doordestination.hpp"
#include "inventorystore.hpp"
#include "manualref.hpp"
#include "neutralstub.hpp"
#include "neutralweather.hpp"
#include "player.hpp"
#include "projectilemanager.hpp"
#include "weather.hpp"

#include "contentloader.hpp"
#include "esmloader.hpp"

namespace MWWorld
{
    namespace
    {
        // Task 0401: the physics world as the dynamic cubemap sees it: land, static geometry and doors, no actors,
        // projectiles or water (the light probe baker casts the same set).
        class PhysicsRayWorld final : public Render::Gi::RayWorld
        {
        public:
            explicit PhysicsRayWorld(const MWPhysics::PhysicsSystem& physics)
                : mPhysics(physics)
            {
            }

            bool cast(
                const vsg::vec3& from, const vsg::vec3& to, vsg::vec3& hitPos, vsg::vec3& hitNormal) const override
            {
                const auto result = mPhysics.castRay(
                    from, to, MWPhysics::Layers::WORLD | MWPhysics::Layers::HEIGHTMAP | MWPhysics::Layers::DOOR);
                if (!result.mHit)
                    return false;
                hitPos = result.mHitPos;
                hitNormal = result.mHitNormal;
                return true;
            }

        private:
            const MWPhysics::PhysicsSystem& mPhysics;
        };

        // Task 0193 (combat stage S5-10): plays what the combat hooks asked for, from the actor (or the player).
        void playNeutralCombatSounds(
            const std::vector<MWPhysics::PhysicsSystem::NeutralSoundOp>& ops, const MWWorld::Ptr& player)
        {
            MWBase::SoundManager* sound = MWBase::Environment::get().getSoundManager();
            for (const MWPhysics::PhysicsSystem::NeutralSoundOp& op : ops)
            {
                const Ptr ptr = op.mPtr.isEmpty() ? player : op.mPtr;
                if (ptr.isEmpty())
                    continue;
                const VFS::Path::Normalized file(op.mFile);
                MWSound::Sound* started = sound->playSound3D(ptr, file, op.mVolume, 1.0f, MWSound::Type::Sfx);
                // What the manager says right after: a null result means no audio device (or a file it cannot read).
                const bool playing = started != nullptr && sound->getSoundPlaying(ptr, file);
                Log(Debug::Info) << "NSOUND " << op.mName << " " << op.mFile << " volume " << op.mVolume
                                 << (started != nullptr ? " started" : " not started")
                                 << (playing ? " playing" : " not playing");
            }
        }
    }

    namespace
    {
        std::vector<std::pair<std::string_view, ESM::Variant>> generateDefaultGameSettings()
        {
            return {
                // Companion (tribunal)
                { "sCompanionShare", ESM::Variant("Companion Share") },
                { "sCompanionWarningMessage", ESM::Variant("Warning message") },
                { "sCompanionWarningButtonOne", ESM::Variant("Button 1") },
                { "sCompanionWarningButtonTwo", ESM::Variant("Button 2") },
                { "sProfitValue", ESM::Variant("Profit Value") },
                { "sTeleportDisabled", ESM::Variant("Teleport disabled") },
                { "sLevitateDisabled", ESM::Variant("Levitate disabled") },
                // Missing in unpatched MW 1.0
                { "sDifficulty", ESM::Variant("Difficulty") },
                { "fDifficultyMult", ESM::Variant(5.f) },
                { "sAuto_Run", ESM::Variant("Auto Run") },
                { "sServiceRefusal", ESM::Variant("Service Refusal") },
                { "sNeedOneSkill", ESM::Variant("Need one skill") },
                { "sNeedTwoSkills", ESM::Variant("Need two skills") },
                { "sEasy", ESM::Variant("Easy") },
                { "sHard", ESM::Variant("Hard") },
                { "sDeleteNote", ESM::Variant("Delete Note") },
                { "sEditNote", ESM::Variant("Edit Note") },
                { "sAdmireSuccess", ESM::Variant("Admire Success") },
                { "sAdmireFail", ESM::Variant("Admire Fail") },
                { "sIntimidateSuccess", ESM::Variant("Intimidate Success") },
                { "sIntimidateFail", ESM::Variant("Intimidate Fail") },
                { "sTauntSuccess", ESM::Variant("Taunt Success") },
                { "sTauntFail", ESM::Variant("Taunt Fail") },
                { "sBribeSuccess", ESM::Variant("Bribe Success") },
                { "sBribeFail", ESM::Variant("Bribe Fail") },
                { "fNPCHealthBarTime", ESM::Variant(5.f) },
                { "fNPCHealthBarFade", ESM::Variant(1.f) },
                { "fFleeDistance", ESM::Variant(3000.f) },
                { "sMaxSale", ESM::Variant("Max Sale") },
                { "sAnd", ESM::Variant("and") },
                // Werewolf (BM)
                { "fWereWolfRunMult", ESM::Variant(1.3f) },
                { "fWereWolfSilverWeaponDamageMult", ESM::Variant(2.f) },
                { "iWerewolfFightMod", ESM::Variant(100) },
                { "iWereWolfFleeMod", ESM::Variant(100) },
                { "iWereWolfLevelToAttack", ESM::Variant(20) },
                { "iWereWolfBounty", ESM::Variant(1000) },
                { "fCombatDistanceWerewolfMod", ESM::Variant(0.3f) },
            };
        }

        // The default globals are in defaultglobals.cpp (task 0213).
    }

    struct GameContentLoader : public ContentLoader
    {
        void addLoader(std::string&& extension, ContentLoader& loader)
        {
            mLoaders.emplace(std::move(extension), &loader);
        }

        void load(const std::filesystem::path& filepath, int& index, MWState::Loading& state) override
        {
            const auto it
                = mLoaders.find(Misc::StringUtils::lowerCase(Files::pathToUnicodeString(filepath.extension())));
            if (it != mLoaders.end())
            {
                const auto filename = filepath.filename();
                Log(Debug::Info) << "Loading content file " << filename;
                state.setDescription(MyGUI::TextIterator::toTagsString(Files::pathToUnicodeString(filename)));
                it->second->load(filepath, index, state);
            }
            else
            {
                std::string msg("Cannot load file: ");
                msg += Files::pathToUnicodeString(filepath);
                throw std::runtime_error(msg.c_str());
            }
        }

    private:
        std::map<std::string, ContentLoader*> mLoaders;
    };

    struct OMWScriptsLoader : public ContentLoader
    {
        ESMStore& mStore;
        OMWScriptsLoader(ESMStore& store)
            : mStore(store)
        {
        }
        void load(const std::filesystem::path& filepath, int& /*index*/, MWState::Loading& state) override
        {
            mStore.addOMWScripts(filepath);
        }
    };

    void World::adjustSky()
    {
        // openeden-vsg: the console's ToggleSky switches vsgopenmw's sky render mode (see toggleSky), so the sky is
        // enabled here by cell type alone.
        bool enabled = isCellExterior() || isCellQuasiExterior();
        if (enabled)
            updateSkyDate();
        mRendering->setSkyEnabled(enabled);
    }

    void World::updateSkyDate()
    {
        // openeden-vsg: vsgopenmw's sky takes the date (moon phases) from here.
        ESM::EpochTimeStamp currentDate = mTimeManager->getEpochTimeStamp();
        mRendering->skySetDate(currentDate.mDay, currentDate.mMonth);
    }

    World::World(MWRender::RenderManager& render, Resource::ResourceSystem* resourceSystem,
        const Files::Collections& fileCollections, const std::vector<std::string>& contentFiles,
        const std::vector<std::string>& groundcoverFiles, ToUTF8::Utf8Encoder* encoder, MWState::Loading& state,
        int activationDistanceOverride, const std::filesystem::path& userDataPath)
        : mLocalScripts(mStore)
        , mWorldModel(mStore, mReaders)
        , mTimeManager(std::make_unique<DateTimeManager>())
        , mGodMode(false)
        , mScriptsEnabled(true)
        , mUserDataPath(userDataPath)
        , mActivationDistanceOverride(activationDistanceOverride)
        , mSwimHeightScale(0.f)
        , mDistanceToFocusObject(-1.f)
        , mTeleportEnabled(true)
        , mLevitationEnabled(true)
        , mGoToJail(false)
        , mDaysInPrison(0)
        , mPlayerTraveling(false)
        , mPlayerInJail(false)
        , mSpellPreloadTimer(0.f)
    {
        mRendering = &render;
        // Task 0146: the conversation's speaker moves its mouth through the renderer (cleared in ~World).
        setNeutralMouthSink([this](const Ptr& speaker, const TriMorph::VisemeWeights& visemes) {
            mRendering->getObjects().setNeutralMouth(speaker, visemes);
        });
        // Task 0452: what a conversation response says about the speaker's gesture (cleared in ~World).
        setNeutralGestureHintSink([this](const Ptr& speaker, std::uint8_t emotion, const std::string& gesture) {
            if (speaker.isEmpty() || !Settings::game().mNeutralActorTalkGestures.get())
                return;
            startNeutralGesture(speaker, mNeutralGestures[speaker.mRef], emotion, gesture);
        });
        // As OpenMW 0.51's NifFileManager did, physics decodes NIF strings with the content encoder.
        mPhysics = std::make_unique<MWPhysics::PhysicsSystem>(
            resourceSystem, encoder ? &encoder->getStatelessEncoder() : nullptr);
        mPhysics->setDebugGeometry(mRendering->getDebugGeometry());
        // Task 0094 stage W1: the rain's splashes find the ground height with a few ray casts a frame (main thread).
        if (mRendering->weatherLook().mSplashes)
            mRendering->setRainGroundProbe([this](const vsg::vec3& from, const vsg::vec3& to, float& hitZ) {
                const MWPhysics::RayCastingResult result = mPhysics->castRay(from, to, {}, {},
                    MWPhysics::Layers::WORLD | MWPhysics::Layers::HEIGHTMAP | MWPhysics::Layers::DOOR);
                if (!result.mHit)
                    return false;
                hitZ = result.mHitPos.z;
                return true;
            });
        if (Settings::rendering().mDynamicCubemap)
        {
            mReflectionRayWorld = std::make_unique<PhysicsRayWorld>(*mPhysics);
            mRendering->setReflectionRayWorld(mReflectionRayWorld.get());
        }

        mContentFiles = contentFiles;
        mESMVersions.resize(mContentFiles.size(), -1);

        loadContentFiles(fileCollections, contentFiles, encoder, state);
        if (state.abort)
            return;
        // openeden-vsg: groundcover (task 0012, V4f); OpenMW passed the loading screen as the listener.
        loadGroundcoverFiles(fileCollections, groundcoverFiles, encoder, nullptr);
        mRendering->setGroundcoverStore(&mGroundcoverStore);

        // openeden-vsg: the Lua manager is created by the Game state after the World, so LuaManager::init() calls
        // contentFilesLoaded() (with OpenMW 0.51's initPreLoad and initPostLoad around it) instead of this constructor.

        // Task 0107 (neutral world, stage N3a-2b): the defaults a Morrowind-format master leaves out are what a session
        // of another game needs too (its plugins define none of Morrowind's globals, and the date setup below reads
        // them); added only with [Game] neutral world, only where missing.
        if (Settings::game().mNeutralWorld.get())
        {
            ensureNeededRecords();
            insertNeutralStubGlobals(mStore);
            insertNeutralStubNewGameGlobals(mStore);
            insertNeutralStubGameSettings(mStore);
            // Task 0109 (stage N3a-3): what the player and the windows read by name.
            insertNeutralStubGameSettingStrings(mStore);
            insertNeutralStubSkills(mStore);
            insertNeutralStubMagicEffects(mStore);
        }

        fillGlobalVariables();

        // Task 0105 (neutral world, stage N3a-2): a session whose content defines no player gets a stub one; a store
        // that has a "Player" (Morrowind, always) is not touched.
        if (Settings::game().mNeutralWorld.get())
        {
            insertNeutralStubPlayer(mStore);
            // Task 0177: with [Game] neutral saves the stub is plain static content and a save may be written
            if (Settings::game().mNeutralSaves.get())
                mStore.allowNeutralStubWrite();
        }

        mStore.setUp();
        mStore.validateRecords(mReaders);
        mStore.movePlayerRecord();

        mSwimHeightScale = mStore.get<ESM::GameSetting>().find("fSwimHeightScale")->mValue.getFloat();
        mWeatherManager = makeWeatherManager();

        if (Settings::navigator().mEnable)
        {
            auto navigatorSettings = DetourNavigator::makeSettingsFromSettingsManager(Debug::Level::Info);
            navigatorSettings.mRecast.mSwimHeightScale = mSwimHeightScale;
            // Task 0357: a neutral (game pack) session has its own updater thread count.
            navigatorSettings.mAsyncNavMeshUpdaterThreads = chooseNavMeshUpdaterThreads(
                Settings::game().mNeutralWorld.get(), navigatorSettings.mAsyncNavMeshUpdaterThreads,
                Settings::navigator().mNeutralAsyncNavMeshUpdaterThreads.get());
            mNavigator = DetourNavigator::makeNavigator(navigatorSettings, mUserDataPath);
        }
        else
        {
            mNavigator = DetourNavigator::makeNavigatorStub();
        }
        mRendering->setNavigator(mNavigator.get());

        // The combat hooks below are installed only with `[Game] neutral combat` on (review fix of task 0171): a
        // session without it (Morrowind, or the setting off) holds none of these functions.
        if (Settings::game().mNeutralCombat.get())
        {
            // Task 0174 (S5-5): where the death ragdoll's baked skeleton maps are kept.
            MWRender::SkyrimRagdoll::setConfiguredMapFolder(MWRender::SkyrimRagdoll::mapFolder(mUserDataPath));
            // Task 0170 (combat stage S5-2): the clip meta of a neutral actor's combat clip comes from its pose
            // controller.
            mPhysics->setNeutralClipMetaProvider(
                [this](const MWWorld::Ptr& ptr) { return mRendering->getObjects().neutralActorClipProgress(ptr); });
            // Task 0183: a run with a fixed frame time (every repeatable test run) waits for the meta of a clip it has
            // just started, so the frame of each combat event does not depend on a worker's speed. A game that is
            // played never blocks on a clip.
            if (std::getenv("OPENEDEN_FIXED_FRAME_TIME") != nullptr)
                mPhysics->setNeutralClipMetaWaitProvider(
                    [this](const MWWorld::Ptr& ptr, int waitMilliseconds) {
                        return mRendering->getObjects().neutralActorClipProgressWaiting(ptr, waitMilliseconds);
                    },
                    2000);

            // Task 0171 stage S5-3b: the timing of the player's swing comes from the sidecar of the attack clip.
            mPhysics->setNeutralPlayerClipMeta([this](std::string_view clip, bool perSex) {
                return mRendering->getObjects().neutralClipMeta(clip, perSex);
            });

            // Task 0171 (combat stage S5-3): the player as the combat hooks see it. Its health is the engine's own
            // (MWMechanics::CreatureStats of the player's Ptr): read for the pack's damage rule, written with the
            // number the pack computed. Main thread, from inside the pack's combatUpdate.
            mPhysics->setNeutralPlayerHooks(
                [this](MWPhysics::PhysicsSystem::NeutralPlayerState& out) {
                    const Ptr player = getPlayerPtr();
                    if (player.isEmpty() || !player.getClass().isActor())
                        return false;
                    const ESM::Position& pos = player.getRefData().getPosition();
                    out.mX = pos.pos[0];
                    out.mY = pos.pos[1];
                    out.mZ = pos.pos[2];
                    out.mHeading = pos.rot[2];
                    out.mPitch = -pos.rot[0]; // task 0178: the camera's pitch is -rot[0] (camera.cpp, setPitch)
                    const MWMechanics::DynamicStat<float>& health
                        = player.getClass().getCreatureStats(player).getHealth();
                    out.mHealth = health.getCurrent();
                    out.mHealthMax = health.getModified();
                    out.mSneaking = player.getClass().getCreatureStats(player).getStance(
                        MWMechanics::CreatureStats::Stance_Sneak); // task 0227
                    // Task 0235: 0 nothing, 1 weapon, 2 spell (MWMechanics::DrawState)
                    out.mDrawState
                        = static_cast<std::uint8_t>(player.getClass().getCreatureStats(player).getDrawState());
                    // Task 0172 (stage S5-4): the attack action. It is only read, never changed, and only because
                    // `[Game] neutral combat` is on (this hook is installed under it).
                    MWBase::InputManager* input = MWBase::Environment::get().getInputManager();
                    MWBase::WindowManager* windows = MWBase::Environment::get().getWindowManager();
                    out.mAttackEnabled
                        = input != nullptr && windows != nullptr && !windows->isGuiMode() && !input->controlsDisabled();
                    out.mAttackHeld = input != nullptr && input->actionIsActive(MWInput::A_Use);
                    // Task 0205: the shout control is the action A_CycleSpellRight (the = key by default).
                    out.mShoutHeld = input != nullptr && input->actionIsActive(MWInput::A_CycleSpellRight);
                    return true;
                },
                [this](float healthAfter, float healthMax) {
                    const Ptr player = getPlayerPtr();
                    if (player.isEmpty() || !player.getClass().isActor())
                        return;
                    MWMechanics::CreatureStats& stats = player.getClass().getCreatureStats(player);
                    MWMechanics::DynamicStat<float> health = stats.getHealth();
                    // Never outside [0, max] (the pack's number is data). Task 0206: the maximum is the pack's when
                    // it reports one (a level up raises it), so the HUD bar's range follows.
                    const MWPhysics::PlayerHealthWrite write = MWPhysics::neutralPlayerHealthWrite(
                        health.getBase(), health.getModifier(), health.getCurrent(), healthAfter, healthMax);
                    if (write.mBase != health.getBase())
                        Log(Debug::Info) << "NCOMBAT player health maximum " << health.getModified() << " -> "
                                         << write.mBase + health.getModifier();
                    health.setBase(write.mBase);
                    health.setCurrent(write.mCurrent);
                    stats.setHealth(health);
                });
        }

        // Task 0251 (riding): the pack's RidingWriter asks for the player's controls and carries the player's body to
        // the saddle. Collision mode off holds the player (no gravity, no collision) where the pack puts him; the
        // first carry also takes the camera out of first person. Main thread, inside the pack's actor update.
        {
            MWPhysics::NeutralRidingHooks riding;
            riding.mControls = [this](openeden::sdk::game::RiderControls& out) {
                const Ptr player = getPlayerPtr();
                if (player.isEmpty() || !player.getClass().isActor())
                    return false;
                out = {};
                out.valid = true;
                out.heading = player.getRefData().getPosition().rot[2];
                MWBase::InputManager* input = MWBase::Environment::get().getInputManager();
                MWBase::WindowManager* windows = MWBase::Environment::get().getWindowManager();
                if (input != nullptr && windows != nullptr && !windows->isGuiMode() && !input->controlsDisabled())
                {
                    // The controls the player's own script (the built-in playercontrols) wrote this frame.
                    const MWBase::LuaManager::ActorControls* controls
                        = MWBase::Environment::get().getLuaManager()->getActorControls(player);
                    if (controls != nullptr)
                    {
                        out.forward = controls->mMovement;
                        out.turn = controls->mSideMovement;
                        out.run = controls->mRun;
                        out.jump = controls->mJump || player.getClass().getMovementSettings(player).mPosition[2] > 0.5f
                            || input->actionIsActive(MWInput::A_Jump); // the player's own script makes it an edge
                        // OPENEDEN_RIDING_TRACE (a developer aid): a line each time the controls change.
                        static const bool trace = std::getenv("OPENEDEN_RIDING_TRACE") != nullptr;
                        static float lastForward = 0.f, lastTurn = 0.f;
                        static bool lastRun = false, lastJump = false;
                        if (trace
                            && (lastForward != out.forward || lastTurn != out.turn || lastRun != out.run
                                || lastJump != out.jump))
                        {
                            lastForward = out.forward;
                            lastTurn = out.turn;
                            lastRun = out.run;
                            lastJump = out.jump;
                            Log(Debug::Info) << "RIDING controls forward " << out.forward << " turn " << out.turn
                                             << " run " << out.run << " jump " << out.jump;
                        }
                    }
                }
                return true;
            };
            riding.mCarry = [this](double x, double y, double z, float heading) {
                const Ptr player = getPlayerPtr();
                if (player.isEmpty())
                    return false;
                if (mPhysics->playerCollisionMode())
                {
                    mPhysics->setPlayerCollisionMode(false);
                    if (mRendering->getCamera()->getMode() == MWRender::Camera::Mode::FirstPerson)
                        mRendering->getCamera()->setMode(MWRender::Camera::Mode::ThirdPerson);
                }
                mPhysics->queueObjectMovement(player, vsg::vec3(0.f, 0.f, 0.f));
                const ESM::Position& pos = player.getRefData().getPosition();
                rotateObject(player, vsg::vec3(pos.rot[0], pos.rot[1], heading), MWBase::RotationFlag_none);
                moveObject(player, vsg::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)));
                return true;
            };
            riding.mRelease = [this](double x, double y, double z) {
                const Ptr player = getPlayerPtr();
                if (player.isEmpty())
                    return false;
                // A little above the horse's feet: the floor rules take him down from there.
                moveObject(
                    player, vsg::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z) + 30.f));
                mPhysics->setPlayerCollisionMode(true);
                return true;
            };
            // Task 0267: the paired clips (the rider's mount and dismount).
            riding.mPairedInfo = [this](std::string_view clip, openeden::sdk::game::PairedClipInfo& out) {
                return mRendering->getObjects().neutralPairedClipInfo(clip, out);
            };
            riding.mPairedPlay = [this](const void* key, std::string_view clip) {
                return mPhysics->queueNeutralPairedClip(key, clip);
            };
            mPhysics->setNeutralRidingHooks(std::move(riding));
        }

        // Task 0291 (swimming): the water a neutral actor stands in, by the grid square of its position.
        mPhysics->setNeutralWaterLookup(
            [this](const MWWorld::CellStore& home, float x, float y) -> std::optional<float> {
                if (!home.isNeutral())
                    return std::nullopt;
                if (!home.isExterior())
                    return neutralWaterLevelAt(home, x, y);
                try
                {
                    const ESM::ExteriorCellLocation location
                        = ESM::positionToExteriorCellLocation(x, y, home.getCell()->getWorldSpace());
                    return neutralWaterLevelAt(mWorldModel.getExterior(location, false), x, y);
                }
                catch (const std::exception&)
                {
                    return std::nullopt; // the square cannot be built: no water
                }
            });

        // Task 0135 stage S4: a neutral actor's go-to request asks the navigator for a path. The agent is the one the
        // session's navmesh is built for (the capsule can only make it narrower), so no second navmesh is made.
        mPhysics->setNeutralPathFinder([this](const vsg::vec3& from, const vsg::vec3& to,
                                           const MWPhysics::NeutralActor::Capsule& capsule,
                                           std::vector<vsg::vec3>& out) {
            Misc::LoadTrace::Scope trace("neutral.pathfind"); // task 0339: a walking NPC's path ask (value = status)
            const DetourNavigator::AgentBounds sessionAgent = getPathfindingAgentBounds(getPlayerConstPtr());
            // Task 0159: a round capsule is a cylinder agent (a box agent's corner is 1.41 times as wide).
            const DetourNavigator::AgentBounds bounds
                = neutralActorAgentBounds(sessionAgent, MWPhysics::NeutralPath::navigationRadius(capsule.mRadius));
            // The first path of an agent size the navigator does not know yet adds it (a navmesh of its own is then
            // built on the worker threads, so the first answers are NavMeshNotFound and the follower asks again).
            if (bounds != sessionAgent && mNeutralPathAgents.insert(bounds).second && !mNavigator->addAgent(bounds))
                return MWPhysics::NeutralPath::FindStatus::NoPath;
            const auto flags
                = static_cast<DetourNavigator::Flags>(DetourNavigator::Flag_walk | DetourNavigator::Flag_openDoor);
            DetourNavigator::Status status = DetourNavigator::findPath(*mNavigator, bounds, from, to, flags,
                DetourNavigator::AreaCosts{}, MWPhysics::NeutralPath::kArrivalRadius, {}, std::back_inserter(out));
            // Task 0336: a goal beyond the navmesh built round the player has no polygon: take the farthest point of
            // the line to it that has one and say Partial (the follower walks it and asks again from there).
            if (Settings::game().mNeutralActorLongPaths.get()
                && (status == DetourNavigator::Status::EndPolygonNotFound
                    || status == DetourNavigator::Status::TargetPolygonNotFound))
                for (const MWWorld::LongPathPull& pull : MWWorld::longPathPulls())
                {
                    const vsg::vec3 nearer = from + (to - from) * pull.mFraction;
                    out.clear();
                    status = DetourNavigator::findPath(*mNavigator, bounds, from, nearer, flags,
                        DetourNavigator::AreaCosts{}, MWPhysics::NeutralPath::kArrivalRadius, {},
                        std::back_inserter(out));
                    if (status == DetourNavigator::Status::Success || status == DetourNavigator::Status::PartialPath)
                    {
                        status = DetourNavigator::Status::PartialPath;
                        break;
                    }
                    if (status != DetourNavigator::Status::EndPolygonNotFound
                        && status != DetourNavigator::Status::TargetPolygonNotFound)
                        break;
                }

            trace.setValue(static_cast<std::int64_t>(status));
            static const bool pathTrace = std::getenv("OPENEDEN_NEUTRAL_ACTOR_TRACE") != nullptr;
            if (pathTrace
                && status != DetourNavigator::Status::Success) // task 0336: the raw answer and the worker queue
                Log(Debug::Info) << "NACTNAV raw status " << DetourNavigator::getMessage(status) << " from " << from.x
                                 << " " << from.y << " " << from.z << " to " << to.x << " " << to.y << " " << to.z
                                 << " radius " << bounds.mHalfExtents.x << " jobs "
                                 << mNavigator->getStats().mUpdater.mJobs;
            switch (status)
            {
                case DetourNavigator::Status::Success:
                    return MWPhysics::NeutralPath::FindStatus::Success;
                case DetourNavigator::Status::PartialPath:
                    // Task 0280: the navmesh of a large creature's agent is built tile by tile on the worker
                    // threads; a partial path while it is being built only means that the tiles are missing.
                    if (capsule.mRadius >= MWPhysics::NeutralMover::kLargeCreatureRadius)
                        return refineNeutralPathStatus(
                            MWPhysics::NeutralPath::FindStatus::Partial, mNavigator->getStats().mUpdater.mJobs != 0);
                    return MWPhysics::NeutralPath::FindStatus::Partial;
                case DetourNavigator::Status::NavMeshNotFound:
                case DetourNavigator::Status::StartPolygonNotFound:
                case DetourNavigator::Status::EndPolygonNotFound:
                case DetourNavigator::Status::TargetPolygonNotFound:
                    return MWPhysics::NeutralPath::FindStatus::NotReady;
                default:
                    return MWPhysics::NeutralPath::FindStatus::NoPath;
            }
        });

        mProjectileManager = std::make_unique<ProjectileManager>(mRendering, mPhysics.get());

        mWorldScene = std::make_unique<Scene>(*this, *mRendering, mPhysics.get(), *mNavigator);
    }

    void World::fillGlobalVariables()
    {
        mGlobalVariables.fill(mStore);
        mTimeManager->setup(mGlobalVariables);
    }

    void World::startNewGame(bool bypass)
    {
        mGoToJail = false;
        mLevitationEnabled = true;
        mTeleportEnabled = true;

        mGodMode = false;
        mScriptsEnabled = true;

        // Rebuild player
        setupPlayer();

        renderPlayer();
        mRendering->getCamera()->reset();

        // we don't want old weather to persist on a new game
        // Note that if reset later, the initial ChangeWeather that the chargen script calls will be lost.
        mWeatherManager.reset();
        mWeatherManager = makeWeatherManager();

        if (!bypass)
        {
            // set new game mark
            mGlobalVariables[Globals::sCharGenState].setInteger(1);
        }
        else
            mGlobalVariables[Globals::sCharGenState].setInteger(-1);

        MWBase::Environment::get().getLuaManager()->newGameStarted();

        // openeden-vsg: running the startup scripts, moving to the start cell and playing the new game video are
        // done by MWState::NewGame over the following frames.

        // enable collision
        if (!mPhysics->toggleCollisionMode())
            mPhysics->toggleCollisionMode();

        MWBase::Environment::get().getWindowManager()->updatePlayer();
        mTimeManager->setup(mGlobalVariables);

        // Initial seed.
        mPrng.seed(mRandomSeed);
    }

    void World::clear()
    {
        mWeatherManager->clear();
        mRendering->clear();
        mProjectileManager->clear();
        mLocalScripts.clear();

        mWorldScene->clear();
        mWorldModel.clear();
        mNeutralSaveBytes.clear();
        mCorpsePoses.clear(); // task 0263
        mCorpseRest.clear();
        // Task 0273b: the actors are gone with the cells: nothing of their speech, speakers, mouths or arrows stays.
        if (mNeutralSceneSpeech)
            mNeutralSceneSpeech->clear();
        mNeutralSpeakers.clear();
        mNeutralMouths.clear();
        if (mNeutralProjectiles)
            mNeutralProjectiles->clear();
        // Task 0209: nothing of the music is saved; a new or loaded game starts a fresh director.
        mNeutralMusic.reset();
        mNeutralMusicTried = false;
        // Queued object operations, fades and sunk gates belong to the world that is gone (a new game starts fresh,
        // a load gives its own counter after this).
        MWBase::Environment::get().getExtensionManager()->resetNeutralObjects(0);

        mStore.clearDynamic();

        if (mPlayer)
        {
            mPlayer->clear();
            mPlayer->set(mStore.get<ESM::NPC>().find(ESM::RefId::stringRefId("Player")));
        }

        mDoorStates.clear();

        mGoToJail = false;
        mTeleportEnabled = true;
        mLevitationEnabled = true;
        mPlayerTraveling = false;
        mPlayerInJail = false;
        mIdsRebuilt = false;

        fillGlobalVariables();
    }

    size_t World::countSavedGameRecords() const
    {
        return mWorldModel.countSavedGameRecords() + mStore.countSavedGameRecords()
            + mGlobalVariables.countSavedGameRecords() + mProjectileManager->countSavedGameRecords()
            + 1 // player record
            + 1 // weather record
            + 1 // levitation/teleport enabled state
            + 1 // camera
            + 1 // random state.
            + (writesNeutralSave() ? 1 : 0); // the neutral world's changes (task 0177)
    }

    size_t World::countSavedGameCells() const
    {
        return mWorldModel.countSavedGameRecords();
    }

    void World::write(ESM::ESMWriter& writer, MWState::Loading& state) const
    {
        Loading::Listener /*dummy_*/ progress;
        writer.startRecord(ESM::REC_RAND);
        writer.writeHNOString("RAND", Misc::Rng::serialize(mPrng));
        writer.endRecord(ESM::REC_RAND);

        // Active cells could have a dirty fog of war, sync it to the CellStore first
        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            MWBase::Environment::get().getWindowManager()->writeFog(cellstore);
        }

        mStore.write(writer, progress); // dynamic Store must be written (and read) before Cells, so that
                                        // references to custom made records will be recognized
        if (writesNeutralSave())
            writeNeutralSave(writer);
        mWorldModel.write(writer, state); // the player's cell needs to be loaded before the player
        mPlayer->write(writer, progress);

        mGlobalVariables.write(writer, progress);
        mWeatherManager->write(writer, progress);
        mProjectileManager->write(writer, progress);

        writer.startRecord(ESM::REC_ENAB);
        writer.writeHNT("TELE", mTeleportEnabled);
        writer.writeHNT("LEVT", mLevitationEnabled);
        writer.endRecord(ESM::REC_ENAB);

        writer.startRecord(ESM::REC_CAM_);
        writer.writeHNT("FIRS", isFirstPerson());
        writer.endRecord(ESM::REC_CAM_);
    }

    void World::readRecord(ESM::ESMReader& reader, uint32_t type)
    {
        switch (type)
        {
            case ESM::REC_ACTC:
                reader.skipRecord();
                return;
            case kNeutralSaveRecord:
                // Kept as bytes here (this runs on the loading worker); restored on the main thread in saveLoaded
                reader.getSubNameIs("NWDA");
                reader.getSubHeader();
                if (reader.getSubSize() > kNeutralSaveMaxBytes)
                    throw std::runtime_error("The save's neutral world record is larger than any this build writes");
                mNeutralSaveBytes.resize(reader.getSubSize());
                if (!mNeutralSaveBytes.empty())
                    reader.getExact(mNeutralSaveBytes.data(), mNeutralSaveBytes.size());
                return;
            case ESM::REC_ENAB:
                reader.getHNT(mTeleportEnabled, "TELE");
                reader.getHNT(mLevitationEnabled, "LEVT");
                return;
            case ESM::REC_RAND:
            {
                auto data = reader.getHNOString("RAND");
                Misc::Rng::deserialize(data, mPrng);
            }
            break;
            case ESM::REC_PLAY:
                if (reader.getFormatVersion() <= ESM::MaxPlayerBeforeCellDataFormatVersion && !mIdsRebuilt)
                {
                    mStore.rebuildIdsIndex();
                    mIdsRebuilt = true;
                }

                mStore.checkPlayer();
                mPlayer->readRecord(reader, type);
                break;
            case ESM::REC_CSTA:
                // We need to rebuild the ESMStore index in order to be able to lookup dynamic records while loading the
                // WorldModel and, afterwards, the player.
                if (!mIdsRebuilt)
                {
                    mStore.rebuildIdsIndex();
                    mIdsRebuilt = true;
                }
                mWorldModel.readRecord(reader, type);
                break;
            default:
                if (!mStore.readRecord(reader, type) && !mGlobalVariables.readRecord(reader, type)
                    && !mWeatherManager->readRecord(reader, type) && !mProjectileManager->readRecord(reader, type))
                {
                    throw std::runtime_error("unknown record in saved game");
                }
                break;
        }
    }

    void World::ensureNeededRecords()
    {
        for (const auto& [id, value] : generateDefaultGameSettings())
        {
            if (mStore.get<ESM::GameSetting>().search(id) == nullptr)
            {
                ESM::GameSetting record;
                record.mId = ESM::RefId::stringRefId(id);
                record.mValue = value;
                record.mRecordFlags = 0;
                mStore.insertStatic(record);
            }
        }

        insertMissingDefaultGlobals(mStore);
    }

    World::~World()
    {
        setNeutralMouthSink({});
        setNeutralGestureHintSink({});
        // Must be cleared before mRendering is destroyed
        if (mProjectileManager)
            mProjectileManager->clear();

        // The renderer outlives the world; it must stop reading the navigator the world owns.
        mRendering->setNavigator(nullptr);
        mRendering->setGroundcoverStore(nullptr);
        mRendering->setReflectionRayWorld(nullptr);
        // The world LOD terrain's pack check runs on a worker that reads the store this World owns.
        mRendering->releaseWorldLod();

        if (Settings::navigator().mWaitForAllJobsOnExit && mNavigator != nullptr)
        {
            Log(Debug::Verbose) << "Waiting for all navmesh jobs to be done...";
            mNavigator->wait(DetourNavigator::WaitConditionType::allJobsDone, nullptr);
        }
    }

    void World::setRandomSeed(uint32_t seed)
    {
        mRandomSeed = seed;
    }

    void World::useDeathCamera()
    {
        mRendering->getCamera()->setMode(MWRender::Camera::Mode::ThirdPerson);
    }

    MWWorld::Player& World::getPlayer()
    {
        return *mPlayer;
    }

    const std::vector<int>& World::getESMVersions() const
    {
        return mESMVersions;
    }

    LocalScripts& World::getLocalScripts()
    {
        return mLocalScripts;
    }

    void World::setGlobalInt(GlobalVariableName name, int value)
    {
        mTimeManager->updateGlobalInt(name, value);
        updateSkyDate();
        mGlobalVariables[name].setInteger(value);
    }

    void World::setGlobalFloat(GlobalVariableName name, float value)
    {
        mTimeManager->updateGlobalFloat(name, value);
        updateSkyDate();
        mGlobalVariables[name].setFloat(value);
    }

    int World::getGlobalInt(GlobalVariableName name) const
    {
        return mGlobalVariables[name].getInteger();
    }

    float World::getGlobalFloat(GlobalVariableName name) const
    {
        return mGlobalVariables[name].getFloat();
    }

    char World::getGlobalVariableType(GlobalVariableName name) const
    {
        return mGlobalVariables.getType(name);
    }

    std::string_view World::getCellName(const MWWorld::CellStore* cell) const
    {
        if (!cell)
            cell = mWorldScene->getCurrentCell();
        return getCellName(*cell->getCell());
    }

    std::string_view World::getCellName(const MWWorld::Cell& cell) const
    {
        if (!cell.isExterior() || !cell.getDisplayName().empty())
            return cell.getDisplayName();

        if (!cell.getRegion().empty())
        {
            std::string_view regionName
                = ESM::visit(ESM::VisitOverload{
                                 [&](const ESM::Cell& cellIn) -> std::string_view {
                                     if (const ESM::Region* region = mStore.get<ESM::Region>().search(cell.getRegion()))
                                         return !region->mName.empty() ? region->mName : region->mId.getRefIdString();
                                     return {};
                                 },
                                 [&](const ESM4::Cell& cellIn) -> std::string_view { return {}; },
                             },
                    cell);
            if (!regionName.empty())
                return regionName;
        }

        if (!cell.getWorldSpace().empty() && ESM::isEsm4Ext(cell.getWorldSpace()))
        {
            if (const ESM4::World* worldspace = mStore.get<ESM4::World>().search(cell.getWorldSpace()))
                if (!worldspace->mFullName.empty())
                    return worldspace->mFullName;
        }

        return mStore.get<ESM::GameSetting>().find("sDefaultCellname")->mValue.getString();
    }

    void World::removeRefScript(const MWWorld::CellRef* ref)
    {
        mLocalScripts.remove(ref);
    }

    Ptr World::searchPtr(const ESM::RefId& name, bool activeOnly, bool searchInContainers)
    {
        Ptr ret;
        // the player is always in an active cell.
        if (name == "Player")
        {
            return mPlayer->getPlayer();
        }

        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            // TODO: caching still doesn't work efficiently here (only works for the one CellStore that the reference is
            // in)
            Ptr ptr = cellstore->getPtr(name);

            if (!ptr.isEmpty())
                return ptr;
        }

        if (!activeOnly)
        {
            ret = mWorldModel.getPtrByRefId(name);
            if (!ret.isEmpty())
                return ret;
        }

        if (searchInContainers)
        {
            for (CellStore* cellstore : mWorldScene->getActiveCells())
            {
                Ptr ptr = cellstore->searchInContainer(name);
                if (!ptr.isEmpty())
                    return ptr;
            }
        }

        Ptr ptr = mPlayer->getPlayer().getClass().getContainerStore(mPlayer->getPlayer()).search(name);

        return ptr;
    }

    Ptr World::getPtr(const ESM::RefId& name, bool activeOnly)
    {
        Ptr ret = searchPtr(name, activeOnly);
        if (!ret.isEmpty())
            return ret;
        std::string error = "Failed to find an instance of object " + name.toDebugString();
        if (activeOnly)
            error += " in active cells";
        throw std::runtime_error(error);
    }

    struct FindContainerVisitor
    {
        ConstPtr mContainedPtr;
        Ptr mResult;

        FindContainerVisitor(const ConstPtr& containedPtr)
            : mContainedPtr(containedPtr)
        {
        }

        bool operator()(const Ptr& ptr)
        {
            if (mContainedPtr.getContainerStore() == &ptr.getClass().getContainerStore(ptr))
            {
                mResult = ptr;
                return false;
            }

            return true;
        }
    };

    Ptr World::findContainer(const ConstPtr& ptr)
    {
        if (ptr.isInCell())
            return Ptr();

        Ptr player = getPlayerPtr();
        if (ptr.getContainerStore() == &player.getClass().getContainerStore(player))
            return player;

        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            FindContainerVisitor visitor(ptr);
            cellstore->forEachType<ESM::Container>(visitor);
            if (visitor.mResult.isEmpty())
                cellstore->forEachType<ESM::Creature>(visitor);
            if (visitor.mResult.isEmpty())
                cellstore->forEachType<ESM::NPC>(visitor);

            if (!visitor.mResult.isEmpty())
                return visitor.mResult;
        }

        return Ptr();
    }

    void World::addContainerScripts(const Ptr& reference, CellStore* cell)
    {
        if (reference.getType() == ESM::Container::sRecordId || reference.getType() == ESM::NPC::sRecordId
            || reference.getType() == ESM::Creature::sRecordId)
        {
            MWWorld::ContainerStore& container = reference.getClass().getContainerStore(reference);
            for (MWWorld::ContainerStoreIterator it = container.begin(); it != container.end(); ++it)
            {
                const auto& script = it->getClass().getScript(*it);
                if (!script.empty())
                {
                    MWWorld::Ptr item = *it;
                    item.mCell = cell;
                    mLocalScripts.add(script, item);
                }
            }
        }
    }

    void World::enable(const Ptr& reference)
    {
        if (!reference.isInCell())
            return;

        if (!reference.getRefData().isEnabled())
        {
            reference.getRefData().enable();

            if (mWorldScene->getActiveCells().find(reference.getCell()) != mWorldScene->getActiveCells().end()
                && reference.getCellRef().getCount())
                mWorldScene->addObjectToScene(reference);

            if (reference.getCellRef().getRefNum().hasContentFile())
            {
                mRendering->pagingEnableObject(mStore.find(reference.getCellRef().getRefId()), reference, true);
            }
        }
    }

    void World::removeContainerScripts(const Ptr& reference)
    {
        if (reference.getType() == ESM::Container::sRecordId || reference.getType() == ESM::NPC::sRecordId
            || reference.getType() == ESM::Creature::sRecordId)
        {
            MWWorld::ContainerStore& container = reference.getClass().getContainerStore(reference);
            for (MWWorld::ContainerStoreIterator it = container.begin(); it != container.end(); ++it)
            {
                const ESM::RefId& script = it->getClass().getScript(*it);
                if (!script.empty())
                {
                    MWWorld::Ptr item = *it;
                    mLocalScripts.remove(item);
                }
            }
        }
    }

    void World::disable(const Ptr& reference)
    {
        if (!reference.getRefData().isEnabled())
            return;

        // disable is a no-op for items in containers
        if (!reference.isInCell())
            return;

        if (reference == getPlayerPtr())
            throw std::runtime_error("can not disable player object");

        reference.getRefData().disable();

        if (reference.getCellRef().getRefNum().hasContentFile())
        {
            mRendering->pagingEnableObject(mStore.find(reference.getCellRef().getRefId()), reference, false);
        }

        if (mWorldScene->getActiveCells().find(reference.getCell()) != mWorldScene->getActiveCells().end()
            && reference.getCellRef().getCount())
        {
            mWorldScene->removeObjectFromScene(reference);
            mWorldScene->addPostponedPhysicsObjects();
        }
    }

    void World::advanceTime(double hours, bool incremental)
    {
        if (!incremental)
        {
            // When we fast-forward time, we should recharge magic items
            // in all loaded cells, using game world time
            float duration = static_cast<float>(hours * 3600);
            const float timeScaleFactor = mTimeManager->getGameTimeScale();
            if (timeScaleFactor != 0.0f)
                duration /= timeScaleFactor;

            rechargeItems(duration, false);
        }

        mWeatherManager->advanceTime(hours, incremental);
        mTimeManager->advanceTime(hours, mGlobalVariables);
        updateSkyDate();

        if (!incremental)
        {
            mRendering->notifyWorldSpaceChanged();
            mProjectileManager->clear();
            mDiscardMovements = true;
        }
    }

    TimeStamp World::getTimeStamp() const
    {
        return mTimeManager->getTimeStamp();
    }

    bool World::toggleSky()
    {
        return mRendering->toggleRenderMode(MWRender::Render_Sky);
    }

    int World::getMasserPhase() const
    {
        return mRendering->skyGetMasserPhase();
    }

    int World::getSecundaPhase() const
    {
        return mRendering->skyGetSecundaPhase();
    }

    void World::setMoonColour(bool red)
    {
        mRendering->skySetMoonColour(red);
    }

    void World::changeToInteriorCell(
        const std::string_view cellName, const ESM::Position& position, bool adjustPlayerPos, bool changeEvent)
    {
        auto& destinationCell = mWorldModel.getInterior(cellName);
        changeToCell(destinationCell.getCell()->getId(), position, adjustPlayerPos, changeEvent);
    }

    void World::changeToCell(
        const ESM::RefId& cellId, const ESM::Position& position, bool adjustPlayerPos, bool changeEvent)
    {
        mPhysics->clearQueuedMovement();
        mDiscardMovements = true;

        auto changeCell = std::make_shared<MWState::ChangeCell>(*mWorldScene);
        changeCell->cell = cellId;
        changeCell->position = position;
        changeCell->changeEvent = changeEvent;
        changeCell->onCellChanged
            = [this, position, adjustPlayerPos, changeEvent](const MWWorld::CellStore& cellStore) {
                  // Movement queued while the cell loaded belongs to the previous cell.
                  mPhysics->clearQueuedMovement();
                  mDiscardMovements = true;
                  if (mCurrentWorldSpace != cellStore.getCell()->getNameId())
                  {
                      if (changeEvent)
                      {
                          mProjectileManager->clear();
                          mRendering->notifyWorldSpaceChanged();
                      }
                      mCurrentWorldSpace = cellStore.getCell()->getNameId();
                  }
                  if (adjustPlayerPos)
                  {
                      auto player = getPlayerPtr();
                      moveObject(player, position.asVec3());
                      rotateObject(player, position.asRotationVec3());
                      adjustPosition(player, true);
                  }
                  mRendering->getCamera()->instantTransition();
              };
        auto& stateMgr = *MWBase::Environment::get().getStateManager();
        stateMgr.pushGameState(changeCell);
        changeCell->pushPreloadState(stateMgr);
    }

    float World::getMaxActivationDistance() const
    {
        if (mActivationDistanceOverride >= 0)
            return static_cast<float>(mActivationDistanceOverride);

        static const int iMaxActivateDist
            = mStore.get<ESM::GameSetting>().find("iMaxActivateDist")->mValue.getInteger();
        return static_cast<float>(iMaxActivateDist);
    }

    MWWorld::Ptr World::getFocusObject()
    {
        if (MWBase::Environment::get().getStateManager()->getState() == MWBase::StateManager::State_NoGame)
            return {};

        float maxDistance;
        const bool inGui = MWBase::Environment::get().getWindowManager()->isGuiMode();
        if (inGui)
        {
            if (MWBase::Environment::get().getWindowManager()->isConsoleMode())
                return getFocusObject(getMaxActivationDistance() * 50, false);
            static const int iMaxInfoDist = mStore.get<ESM::GameSetting>().find("iMaxInfoDist")->mValue.getInteger();
            maxDistance = static_cast<float>(iMaxInfoDist);
        }
        else
            maxDistance = getMaxActivationDistance();

        const MWWorld::Ptr player = mPlayer->getPlayer();
        const float telekinesisMagnitude = player.getClass()
                                               .getCreatureStats(player)
                                               .getMagicEffects()
                                               .getOrDefault(ESM::MagicEffect::Telekinesis)
                                               .getMagnitude();
        MWWorld::Ptr focusObject = getFocusObject(maxDistance + feetToGameUnits(telekinesisMagnitude), true);

        if (!focusObject.isEmpty() && mDistanceToFocusObject > maxDistance
            && !focusObject.getClass().allowTelekinesis(focusObject) && !inGui)
            return {};
        return focusObject;
    }

    float World::getDistanceToFocusObject()
    {
        return mDistanceToFocusObject;
    }

    vsg::vec3 World::getActorHeadPosition(const MWWorld::ConstPtr& actor) const
    {
        if (auto* anim = mRendering->getObject(actor))
        {
            auto node = anim->headTransform();
            if (!node.empty())
                return vsgUtil::computePosition(node);
        }
        return actor.getRefData().getPosition().asVec3();
    }

    void World::deleteObject(const Ptr& ptr)
    {
        if (!ptr.mRef->isDeleted() && ptr.getContainerStore() == nullptr)
        {
            if (ptr == getPlayerPtr())
                throw std::runtime_error("can not delete player object");

            ptr.getCellRef().setCount(0);

            if (ptr.isInCell()
                && mWorldScene->getActiveCells().find(ptr.getCell()) != mWorldScene->getActiveCells().end()
                && ptr.getRefData().isEnabled())
            {
                mWorldScene->removeObjectFromScene(ptr);
                mLocalScripts.remove(ptr);
                removeContainerScripts(ptr);
            }
        }
    }

    void World::undeleteObject(const Ptr& ptr)
    {
        if (!ptr.getCellRef().hasContentFile())
            return;
        if (ptr.mRef->isDeleted())
        {
            ptr.getCellRef().setCount(1);
            if (mWorldScene->getActiveCells().find(ptr.getCell()) != mWorldScene->getActiveCells().end()
                && ptr.getRefData().isEnabled())
            {
                mWorldScene->addObjectToScene(ptr);
                const auto& script = ptr.getClass().getScript(ptr);
                if (!script.empty())
                    mLocalScripts.add(script, ptr);
                addContainerScripts(ptr, ptr.getCell());
            }
        }
    }

    MWWorld::Ptr World::moveObject(
        const Ptr& ptr, CellStore* newCell, const vsg::vec3& position, bool movePhysics, bool keepActive)
    {
        ESM::Position pos = ptr.getRefData().getPosition();
        std::memcpy(pos.pos, &position, sizeof(vsg::vec3));
        ptr.getRefData().setPosition(pos);

        CellStore* currCell = ptr.isInCell()
            ? ptr.getCell()
            : nullptr; // currCell == nullptr should only happen for player, during initial startup
        bool isPlayer = ptr == mPlayer->getPlayer();
        bool haveToMove = isPlayer || (currCell && mWorldScene->isCellActive(*currCell));
        MWWorld::Ptr newPtr = ptr;

        if (!isPlayer && !currCell)
            throw std::runtime_error("Can not move actor " + ptr.getCellRef().getRefId().toDebugString()
                + " to another cell: current cell is nullptr");

        if (!newCell)
            throw std::runtime_error("Can not move actor " + ptr.getCellRef().getRefId().toDebugString()
                + " to another cell: new cell is nullptr");

        if (currCell != newCell)
        {

            if (isPlayer)
            {
                if (!newCell->isExterior())
                    changeToInteriorCell(newCell->getCell()->getNameId(), pos, false);
                else
                {
                    if (mWorldScene->isCellActive(*newCell))
                        mWorldScene->changePlayerCell(*newCell);
                    else
                        changeToCell(newCell->getCell()->getId(), pos, false);
                }
                newPtr = getPlayerPtr();
            }
            else
            {
                removeContainerScripts(ptr);
                bool currCellActive = mWorldScene->isCellActive(*currCell);
                bool newCellActive = mWorldScene->isCellActive(*newCell);
                if (!currCellActive && newCellActive)
                {
                    newPtr = currCell->moveTo(ptr, newCell);
                    if (newPtr.getRefData().isEnabled())
                        mWorldScene->addObjectToScene(newPtr);

                    const auto& script = newPtr.getClass().getScript(newPtr);
                    if (!script.empty())
                    {
                        mLocalScripts.add(script, newPtr);
                    }
                    addContainerScripts(newPtr, newCell);
                }
                else if (!newCellActive && currCellActive)
                {
                    mWorldScene->removeObjectFromScene(ptr, keepActive);
                    mLocalScripts.remove(ptr);
                    removeContainerScripts(ptr);
                    haveToMove = false;

                    newPtr = currCell->moveTo(ptr, newCell);
                }
                else if (!currCellActive && !newCellActive)
                    newPtr = currCell->moveTo(ptr, newCell);
                else // both cells active
                {
                    newPtr = currCell->moveTo(ptr, newCell);

                    mWorldScene->updatePendingPtr(ptr, newPtr); // task 0060
                    mRendering->updatePtr(ptr, newPtr);
                    MWBase::Environment::get().getSoundManager()->updatePtr(ptr, newPtr);
                    mPhysics->updatePtr(ptr, newPtr);

                    MWBase::MechanicsManager* mechMgr = MWBase::Environment::get().getMechanicsManager();
                    mechMgr->updateCell(ptr, newPtr);

                    const auto& script = ptr.getClass().getScript(ptr);
                    if (!script.empty())
                    {
                        mLocalScripts.remove(ptr);
                        removeContainerScripts(ptr);
                        mLocalScripts.add(script, newPtr);
                        addContainerScripts(newPtr, newCell);
                    }
                }
            }

            MWBase::Environment::get().getWindowManager()->updateConsoleObjectPtr(ptr, newPtr);
            MWBase::Environment::get().getScriptManager()->getGlobalScripts().updatePtrs(ptr, newPtr);
        }
        if (haveToMove)
        {
            mRendering->moveObject(newPtr, position);
            if (movePhysics)
            {
                mPhysics->updatePosition(newPtr);
                if (const MWPhysics::Object* object = mPhysics->getObject(newPtr))
                    updateNavigatorObject(*object);
            }
        }

        if (isPlayer)
        {
            if (mWorldScene->needToChangeCellGrid(position))
            {
                auto changeCellGrid = std::make_shared<MWState::ChangeCell>(*mWorldScene);
                changeCellGrid->cell = newCell->getCell()->getId();
                changeCellGrid->position = pos;
                changeCellGrid->incrementalLoad = true; // task 0060: only a border crossing
                auto& stateMgr = *MWBase::Environment::get().getStateManager();
                stateMgr.pushGameState(changeCellGrid);
                changeCellGrid->pushPreloadState(stateMgr);
            }
            else
                mWorldScene->playerMoved(position);
        }
        else
        {
            mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
            mWorldScene->removeFromPagedRefs(newPtr);
        }

        return newPtr;
    }

    MWWorld::Ptr World::moveObject(const Ptr& ptr, const vsg::vec3& position, bool movePhysics, bool moveToActive)
    {
        CellStore* cell = ptr.getCell();
        ESM::RefId worldspaceId
            = cell->isExterior() ? cell->getCell()->getWorldSpace() : ESM::Cell::sDefaultWorldspaceId;
        const ESM::ExteriorCellLocation index
            = ESM::positionToExteriorCellLocation(position.x, position.y, worldspaceId);

        CellStore* newCell = cell->isExterior() ? &mWorldModel.getExterior(index) : nullptr;
        bool isCellActive = getPlayerPtr().isInCell() && getPlayerPtr().getCell()->isExterior()
            && (newCell && mWorldScene->isCellActive(*newCell));

        if (cell->isExterior() || (moveToActive && isCellActive && ptr.getClass().isActor()))
            cell = newCell;

        return moveObject(ptr, cell, position, movePhysics);
    }

    MWWorld::Ptr World::moveObjectBy(const Ptr& ptr, const vsg::vec3& vec, bool moveToActive)
    {
        auto* actor = mPhysics->getActor(ptr);
        vsg::vec3 newpos = vsg::vec3(ptr.getRefData().getPosition().asVec3()) + vec;
        if (actor)
            actor->adjustPosition(vec);
        if (ptr.getClass().isActor())
            return moveObject(ptr, newpos, false, moveToActive && ptr != getPlayerPtr());
        return moveObject(ptr, newpos);
    }

    void World::scaleObject(const Ptr& ptr, float scale, bool force)
    {
        if (!force && scale == ptr.getCellRef().getScale())
            return;
        if (mPhysics->getActor(ptr))
            mNavigator->removeAgent(getPathfindingAgentBounds(ptr));

        ptr.getCellRef().setScale(scale);
        mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
        mWorldScene->removeFromPagedRefs(ptr);

        // if(ptr.getRefData().getBaseNode() != nullptr)
        mWorldScene->updateObjectScale(ptr);

        if (mPhysics->getActor(ptr))
        {
            const DetourNavigator::AgentBounds agentBounds = getPathfindingAgentBounds(ptr);
            if (!mNavigator->addAgent(agentBounds))
                Log(Debug::Warning) << "Scaled agent bounds are not supported by navigator: " << agentBounds;
        }
        else if (const auto object = mPhysics->getObject(ptr))
            updateNavigatorObject(*object);
    }

    void World::rotateObject(const Ptr& ptr, const vsg::vec3& rot, MWBase::RotationFlags flags)
    {
        ESM::Position pos = ptr.getRefData().getPosition();
        float* objRot = pos.rot;
        if (flags & MWBase::RotationFlag_adjust)
        {
            objRot[0] += rot.x;
            objRot[1] += rot.y;
            objRot[2] += rot.z;
        }
        else
        {
            objRot[0] = rot.x;
            objRot[1] = rot.y;
            objRot[2] = rot.z;
        }

        if (ptr.getClass().isActor())
        {
            /* HACK? Actors shouldn't really be rotating around X (or Y), but
             * currently it's done so for rotating the camera, which needs
             * clamping.
             */
            objRot[0] = std::clamp(objRot[0], -Misc::VsgMath::PI_2f, Misc::VsgMath::PI_2f);
            objRot[1] = static_cast<float>(Misc::normalizeAngle(objRot[1]));
            objRot[2] = static_cast<float>(Misc::normalizeAngle(objRot[2]));
        }

        ptr.getRefData().setPosition(pos);

        mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
        mWorldScene->removeFromPagedRefs(ptr);

        // if(ptr.getRefData().getBaseNode() != nullptr)
        {
            const auto order
                = flags & MWBase::RotationFlag_inverseOrder ? RotationOrder::inverse : RotationOrder::direct;
            mWorldScene->updateObjectRotation(ptr, order);

            if (const auto object = mPhysics->getObject(ptr))
                updateNavigatorObject(*object);
        }
    }

    void World::adjustPosition(const Ptr& ptr, bool force)
    {
        if (ptr.isEmpty())
        {
            Log(Debug::Warning) << "Unable to adjust position for empty object";
            return;
        }

        if (!ptr.isInCell())
        {
            // will be adjusted when Ptr's cell becomes active
            return;
        }
        vsg::vec3 pos(ptr.getRefData().getPosition().asVec3());

        const float terrainHeight = ptr.getCell()->isExterior()
            ? getTerrainHeightAt(pos, ptr.getCell()->getCell()->getWorldSpace())
            : -std::numeric_limits<float>::max();
        pos.z = std::max(pos.z, terrainHeight)
            + 20; // place slightly above terrain. will snap down to ground with code below

        // We still should trace down dead persistent actors - they do not use the "swimdeath" animation.
        bool swims = ptr.getClass().isActor() && isSwimming(ptr)
            && !(ptr.getClass().isPersistent(ptr) && ptr.getClass().getCreatureStats(ptr).isDeathAnimationFinished());
        if (force || !ptr.getClass().isActor() || (!isFlying(ptr) && !swims && isActorCollisionEnabled(ptr)))
        {
            float height = static_cast<float>(ESM::getCellSize(ptr.getCell()->getCell()->getWorldSpace()));
            vsg::vec3 traced = mPhysics->traceDown(ptr, pos, height);
            pos.z = std::min(pos.z, traced.z);
        }

        moveObject(ptr, ptr.getCell(), pos);
    }

    void World::fixPosition()
    {
        const MWWorld::Ptr actor = getPlayerPtr();
        const float distance = 128.f;
        ESM::Position esmPos = actor.getRefData().getPosition();
        const vsg::dquat orientation = Misc::VsgMath::makeRotateFromAxis(esmPos.rot[2], vsg::vec3(0, 0, -1));
        vsg::vec3 pos(esmPos.asVec3());

        int direction = 0;
        int fallbackDirections[4] = { direction, (direction + 3) % 4, (direction + 2) % 4, (direction + 1) % 4 };

        vsg::vec3 targetPos = pos;
        for (int i = 0; i < 4; ++i)
        {
            direction = fallbackDirections[i];
            if (direction == 0)
                targetPos = pos + (vsg::quat(orientation) * vsg::vec3(0, 1, 0)) * distance;
            else if (direction == 1)
                targetPos = pos - (vsg::quat(orientation) * vsg::vec3(0, 1, 0)) * distance;
            else if (direction == 2)
                targetPos = pos - (vsg::quat(orientation) * vsg::vec3(1, 0, 0)) * distance;
            else if (direction == 3)
                targetPos = pos + (vsg::quat(orientation) * vsg::vec3(1, 0, 0)) * distance;

            // destination is free
            if (!mPhysics->castRay(pos, targetPos, MWPhysics::Layers::WORLD | MWPhysics::Layers::DOOR).mHit)
                break;
        }
        targetPos.z += distance / 2.f; // move up a bit to get out from geometry, will snap down later
        float height = static_cast<float>(ESM::getCellSize(actor.getCell()->getCell()->getWorldSpace()));
        vsg::vec3 traced = mPhysics->traceDown(actor, targetPos, height);
        if (traced != pos)
        {
            esmPos.pos[0] = traced.x;
            esmPos.pos[1] = traced.y;
            esmPos.pos[2] = traced.z;
            ESM::RefId cell = actor.getCell()->getCell()->getId();
            MWWorld::ActionTeleport(cell, esmPos, false).execute(actor);
        }
    }

    void World::rotateWorldObject(const Ptr& ptr, const vsg::dquat& rotate)
    {
        // if(ptr.getRefData().getBaseNode() != nullptr)
        {
            mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
            mWorldScene->removeFromPagedRefs(ptr);

            mRendering->rotateObject(ptr, rotate);
            mPhysics->updateRotation(ptr, rotate);

            if (const auto object = mPhysics->getObject(ptr))
                updateNavigatorObject(*object);
        }
    }

    MWWorld::Ptr World::placeObject(const MWWorld::ConstPtr& ptr, MWWorld::CellStore* cell, const ESM::Position& pos)
    {
        return copyObjectToCell(ptr, cell, pos, ptr.getCellRef().getCount(), false);
    }

    MWWorld::Ptr World::safePlaceObject(const ConstPtr& ptr, const ConstPtr& referenceObject,
        MWWorld::CellStore* referenceCell, int direction, float distance)
    {
        ESM::Position ipos = referenceObject.getRefData().getPosition();
        vsg::vec3 pos(ipos.asVec3());
        const vsg::dquat orientation = Misc::VsgMath::makeRotateFromAxis(ipos.rot[2], vsg::vec3(0, 0, -1));

        int fallbackDirections[4] = { direction, (direction + 3) % 4, (direction + 2) % 4, (direction + 1) % 4 };

        vsg::vec3 spawnPoint = pos;

        for (int i = 0; i < 4; ++i)
        {
            direction = fallbackDirections[i];
            if (direction == 0)
                spawnPoint = pos + (vsg::quat(orientation) * vsg::vec3(0, 1, 0)) * distance;
            else if (direction == 1)
                spawnPoint = pos - (vsg::quat(orientation) * vsg::vec3(0, 1, 0)) * distance;
            else if (direction == 2)
                spawnPoint = pos - (vsg::quat(orientation) * vsg::vec3(1, 0, 0)) * distance;
            else if (direction == 3)
                spawnPoint = pos + (vsg::quat(orientation) * vsg::vec3(1, 0, 0)) * distance;

            if (!ptr.getClass().isActor())
                break;

            // check if spawn point is safe, fall back to another direction if not
            spawnPoint.z += 30; // move up a little to account for slopes, will snap down later

            if (!mPhysics
                     ->castRay(spawnPoint, vsg::vec3(pos.x, pos.y, pos.z + 20),
                         MWPhysics::Layers::WORLD | MWPhysics::Layers::DOOR)
                     .mHit)
            {
                // safe
                break;
            }
        }
        ipos.pos[0] = spawnPoint.x;
        ipos.pos[1] = spawnPoint.y;
        ipos.pos[2] = spawnPoint.z;

        if (referenceObject.getClass().isActor())
        {
            ipos.rot[0] = 0;
            ipos.rot[1] = 0;
        }

        MWWorld::Ptr placed = copyObjectToCell(ptr, referenceCell, ipos, ptr.getCellRef().getCount(), false);
        adjustPosition(placed, true); // snap to ground
        return placed;
    }

    void World::queueMovement(const Ptr& ptr, const vsg::vec3& velocity)
    {
        mPhysics->queueObjectMovement(ptr, velocity);
        if (ptr == MWMechanics::getPlayer())
            MWBase::Environment::get().getSoundManager()->setListenerVel(velocity);
    }

    void World::updateAnimatedCollisionShape(const Ptr& ptr)
    {
        mPhysics->updateAnimatedCollisionShape(ptr);
    }

    // Task 0211: the place the player stands in, for a game pack's story manager. Nothing for a Morrowind cell.
    void World::notifyNeutralPlayerPlace()
    {
        const CellStore* store = getPlayerPtr().getCell();
        if (store == nullptr || store->getCell() == nullptr)
            return;
        const MWWorld::Cell& cell = *store->getCell();
        openeden::sdk::game::PlayerPlace place;
        if (cell.isExterior())
        {
            const NeutralWorldspace* world = mWorldModel.neutralWorldspace(cell.getWorldSpace());
            if (world == nullptr)
                return;
            place.world = world->mWorld;
            place.gridX = cell.getGridX();
            place.gridY = cell.getGridY();
        }
        else
        {
            const openeden::sdk::game::WorldCell* neutral = store->neutralCell();
            static const bool placeTrace0 = std::getenv("OPENEDEN_PLACE_TRACE") != nullptr;
            if (placeTrace0 && neutral == nullptr)
                Log(Debug::Info) << "NPLACE interior store without a neutral cell: " << store->getCell()->getNameId();
            if (neutral == nullptr)
                return;
            place.interior = true;
            place.cell = neutral->id;
        }
        static const bool placeTrace = std::getenv("OPENEDEN_PLACE_TRACE") != nullptr;
        if (placeTrace)
            Log(Debug::Info) << "NPLACE interior " << place.interior << " cell " << place.cell << " world "
                             << place.world;
        mPhysics->notifyNeutralPlayerPlace(place);
    }

    void World::doPhysics(float duration)
    {
        processDoors(duration);
        mProjectileManager->update(duration);
        {
            // Task 0135: neutral actors that are not yet on the floor fall (or are snapped), and grounded ones with a
            // movement request walk, before the step, so the step commits their new body position. Main thread; an
            // empty list costs one test.
            {
                // Task 0135 stage S5: the pack's AI packages follow the game's clock. OPENEDEN_NEUTRAL_ACTOR_HOUR=<h>
                // (a developer aid, not a setting) pins the hour of the day.
                static const float pinnedHour = []() {
                    const char* text = std::getenv("OPENEDEN_NEUTRAL_ACTOR_HOUR");
                    return text != nullptr ? static_cast<float>(std::atof(text)) : -1.f;
                }();
                const MWWorld::TimeStamp now = getTimeStamp();
                mPhysics->setNeutralClock(pinnedHour >= 0.f ? pinnedHour : now.getHour(), now.getDay());
            }
            mPhysics->setNeutralFocus(getPlayerPtr().getRefData().getPosition().asVec3());
            notifyNeutralPlayerPlace();
            {
                Misc::LoadTrace::Scope trace(
                    "physics.neutral.actors"); // task 0323: the pack's actor, AI and combat update
                mPhysics->updateNeutralActors(duration);
            }
            // Task 0399: the grass bends away from the player and the nearest actors (the table is fixed-size).
            if (Settings::rendering().mGrassCollision)
            {
                const vsg::vec3 playerFeet = getPlayerPtr().getRefData().getPosition().asVec3();
                Render::GrassBend::Nearest nearest(playerFeet.x, playerFeet.y, playerFeet.z);
                nearest.offer({ playerFeet.x, playerFeet.y, playerFeet.z, MWPhysics::NeutralActor::kRadius });
                mPhysics->collectNeutralActorFootprints(nearest);
                mRendering->setGrassActors(&nearest);
            }
            else
                mRendering->setGrassActors(nullptr);
            for (const MWWorld::Ptr& ptr : mPhysics->getNeutralActorsMoved())
            {
                mRendering->moveObject(ptr, ptr.getRefData().getPosition().asVec3());
                mPhysics->updatePosition(ptr);
            }
            for (const MWWorld::Ptr& ptr : mPhysics->getNeutralActorsTurned())
            {
                // Task 0454: whatever else turns the actor (a walk, a furniture use, a placement) ends a turn clip.
                if (Settings::game().mNeutralActorTurnClips.get())
                    mRendering->getObjects().cancelNeutralActorTurn(ptr);
                mRendering->rotateObject(ptr, neutralActorQuaternion(ptr.getRefData().getPosition()));
            }
            // Task 0157: doors that open for walking neutral actors sink into the floor and rise again (drawn object,
            // body and navigator shape; see mwphysics/neutraldoorswing.hpp).
            for (const auto& move : mPhysics->getNeutralDoorsMoved())
            {
                if (move.mAnimated)
                {
                    // Task 0232: the model swings by its own sequence; only the collision sinks (once, at half way).
                    mRendering->getObjects().setNeutralObjectOpen(move.mPtr, move.mProgress, move.mClosing);
                    if (!move.mMoveBody)
                        continue;
                    ESM::Position animatedPos = move.mPtr.getRefData().getPosition();
                    animatedPos.pos[2] = move.mZ;
                    move.mPtr.getRefData().setPosition(animatedPos);
                    mPhysics->updatePosition(move.mPtr);
                    if (const auto object = mPhysics->getObject(move.mPtr))
                        updateNavigatorObject(*object);
                    continue;
                }
                ESM::Position pos = move.mPtr.getRefData().getPosition();
                pos.pos[2] = move.mZ;
                move.mPtr.getRefData().setPosition(pos);
                mRendering->moveObject(move.mPtr, pos.asVec3());
                mPhysics->updatePosition(move.mPtr);
                if (const auto object = mPhysics->getObject(move.mPtr))
                    updateNavigatorObject(*object);
            }
            // Task 0232: the lid of a container whose inventory window is open lifts, and falls when the window goes.
            {
                MWPhysics::PhysicsSystem::NeutralLid& lid = mPhysics->neutralLid();
                if (!lid.mPtr.isEmpty())
                {
                    if (lid.mPendingOpen)
                    {
                        mRendering->getObjects().setNeutralObjectTarget(lid.mPtr, true);
                        lid.mPendingOpen = false;
                    }
                    const bool window = MWBase::Environment::get().getWindowManager()->isGuiMode();
                    lid.mSawWindow = lid.mSawWindow || window;
                    if (MWPhysics::NeutralDoor::lidShouldClose(lid.mSawWindow, window, lid.mAge))
                    {
                        mRendering->getObjects().setNeutralObjectTarget(lid.mPtr, false);
                        lid = MWPhysics::PhysicsSystem::NeutralLid{};
                    }
                }
            }
            // Task 0135 stage S6b: a sit or sleep pose starts or ends.
            for (const auto& change : mPhysics->getNeutralPoseChanges())
                mRendering->getObjects().setNeutralActorPose(change.mPtr, change.mClip, change.mClipPerSex);
            // Task 0170: a combat clip starts (a name) or stops (empty) on a drawn neutral actor.
            for (const auto& op : mPhysics->getNeutralClipOps())
                mRendering->getObjects().playNeutralActorClip(op.mPtr, op.mClip, op.mPerSex);
            // Task 0454: after the pose and combat clips (a kill move's paired clip starts the same frame as its
            // heading): a standing turn plays its clip, or the object takes the heading at once.
            for (const auto& turn : mPhysics->getNeutralStandingTurns())
                if (!mRendering->getObjects().startNeutralActorTurn(turn.mPtr, turn.mBase, turn.mFrom, turn.mTo))
                    mRendering->rotateObject(turn.mPtr, neutralActorQuaternion(turn.mBase));
            // Task 0178: after the clips (a new clip starts at speed 1), the draw speed of a bow; then the arrows.
            for (const auto& op : mPhysics->getNeutralClipSpeedOps())
                mRendering->getObjects().setNeutralActorClipSpeed(op.mPtr, op.mMultiplier);
            // Task 0193 (combat stage S5-10): the combat sounds, played from the actor (or the player).
            if (!mPhysics->getNeutralSoundOps().empty())
                playNeutralCombatSounds(mPhysics->getNeutralSoundOps(), getPlayerPtr());
            if (!mPhysics->getNeutralProjectileOps().empty())
            {
                if (!mNeutralProjectiles)
                    mNeutralProjectiles = std::make_unique<NeutralProjectiles>();
                mNeutralProjectiles->apply(mPhysics->getNeutralProjectileOps(), *mRendering);
            }
            // Task 0148: the locomotion blend of a drawn neutral actor follows the speed it really moved at.
            if (Settings::game().mNeutralActorLocomotion.get())
                for (const auto& report : mPhysics->getNeutralActorSpeeds())
                    mRendering->getObjects().setNeutralActorSpeed(report.mPtr, report.mSpeed);
            // Task 0194: the pack's scene lines: voice through the sound manager, text as a message box
            static std::uint64_t speechFrame = 0; // frames this block ran (a trace of the lines below)
            ++speechFrame;
            if (!mNeutralSceneSpeech)
                mNeutralSceneSpeech = std::make_unique<NeutralSceneSpeech>();
            // Task 0273b: an actor whose cell unloaded loses its lines, its `Ptr`, its mouth and its corpse rest record
            for (const void* removed : mPhysics->takeNeutralRemoved())
            {
                forgetNeutralSpeaker(mNeutralSceneSpeech.get(), mNeutralSpeakers, mNeutralMouths, removed);
                mCorpseRest.erase(static_cast<const MWWorld::LiveCellRefBase*>(removed));
            }
            for (const auto& line : mPhysics->getNeutralSpeech())
            {
                mNeutralSpeakers[line.mPtr.mRef] = line.mPtr;
                mNeutralSceneSpeech->add(line.mPtr.mRef, line.mText, line.mVoice);
            }
            if (mNeutralSceneSpeech->pending() != 0)
            {
                class SpeechSink final : public NeutralSceneSpeech::Sink
                {
                public:
                    SpeechSink(std::map<const void*, Ptr>& speakers, std::uint64_t frame)
                        : mSpeakers(speakers)
                        , mFrame(frame)
                    {
                    }
                    bool active(const void* actor) override
                    {
                        MWBase::SoundManager* sound = MWBase::Environment::get().getSoundManager();
                        return sound != nullptr && sound->sayActive(mSpeakers[actor]);
                    }
                    void say(const void* actor, const std::string& path) override
                    {
                        MWBase::SoundManager* sound = MWBase::Environment::get().getSoundManager();
                        Log(Debug::Info) << "SCENESPEECH voice " << path;
                        if (sound != nullptr)
                            sound->say(
                                mSpeakers[actor], Misc::ResourceHelpers::correctSoundPath(VFS::Path::Normalized(path)));
                    }
                    void subtitle(const void* actor, const std::string& text) override
                    {
                        const Ptr& ptr = mSpeakers[actor];
                        std::string line = std::string(ptr.getClass().getName(ptr)) + ": " + text;
                        Log(Debug::Info) << "SCENESPEECH subtitle (frame " << mFrame << ") " << line;
                        MWBase::Environment::get().getWindowManager()->messageBox(line);
                    }

                private:
                    std::map<const void*, Ptr>& mSpeakers;
                    std::uint64_t mFrame;
                } sink(mNeutralSpeakers, speechFrame);
                mNeutralSceneSpeech->update(sink);
            }
            // Task 0235 (`[Game] neutral lip sync`): a speaker of the pack's scene lines (barks, scenes) moves its
            // mouth as a conversation's speaker does, from the `.lip` data of the line that plays. The driver lives
            // while the actor has lines or its mouth is open.
            if (Settings::game().mNeutralLipSync.get())
            {
                for (const auto& line : mPhysics->getNeutralSpeech())
                    mNeutralMouths.try_emplace(line.mPtr.mRef);
                for (auto it = mNeutralMouths.begin(); it != mNeutralMouths.end();)
                {
                    const auto speaker = mNeutralSpeakers.find(it->first);
                    if (speaker == mNeutralSpeakers.end())
                    {
                        it = mNeutralMouths.erase(it);
                        continue;
                    }
                    const bool saying = driveNeutralMouth(it->second, speaker->second);
                    if (!saying && !it->second.open() && !mNeutralSceneSpeech->busy(it->first))
                        it = mNeutralMouths.erase(it);
                    else
                        ++it;
                }
            }
            // Task 0445 (`[Game] neutral actor look at`): who turns the head toward whom.
            if (Settings::game().mNeutralActorLookAt.get())
                updateNeutralGaze();
            // Task 0452 (`[Game] neutral actor talk gestures`): a standing person gestures while it speaks.
            if (Settings::game().mNeutralActorTalkGestures.get())
                updateNeutralGestures();
            // Task 0174 (S5-5): an actor the pack reported dead becomes a ragdoll (humanoids that have a bone table).
            for (const MWWorld::Ptr& ptr : mPhysics->getNeutralDeaths())
                startNeutralRagdoll(ptr);
        }
        {
            Misc::LoadTrace::Scope trace("physics.step"); // task 0323
            mPhysics->stepSimulation(duration, mDiscardMovements);
        }
        if (mPhysics->actorRagdollCount() != 0)
            updateNeutralRagdolls();
        mProjectileManager->processHits();
        mDiscardMovements = false;
        mPhysics->moveActors();
    }

    void World::startNeutralGesture(
        const Ptr& ptr, NeutralGestureState& state, std::uint8_t emotion, const std::string& named)
    {
        // The response's named gesture first, else the emotion's set, picked by a seed of the placement and how many
        // times this person has gestured. At most one gesture starts every kGapSeconds.
        // The gap is real time: a conversation box pauses the simulation, so no simulation clock runs while it is open.
        mNeutralGestureClock
            = std::chrono::duration<float>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (mNeutralGestureClock - state.mLastStart < HavokPack::TalkGesture::kGapSeconds)
            return;
        HavokPack::TalkGesture::Choice choice = HavokPack::TalkGesture::fromEncoded(named);
        const bool fromData = choice.valid();
        if (!choice.valid())
        {
            const std::uint64_t seed
                = (static_cast<std::uint64_t>(ptr.getCellRef().getRefNum().mIndex) << 24) ^ state.mSerial;
            choice = HavokPack::TalkGesture::choose(HavokPack::TalkGesture::moodOf(emotion), seed);
        }
        ++state.mSerial;
        state.mLastStart = mNeutralGestureClock;
        state.mSaying = true;
        mRendering->getObjects().playNeutralActorGesture(ptr, choice.mName, choice.mShared);
        static const bool trace = std::getenv("OPENEDEN_GESTURE_TRACE") != nullptr;
        if (trace)
            Log(Debug::Info) << "GESTURE " << ptr.getCellRef().getRefId() << " t=" << mNeutralGestureClock
                             << " emotion=" << int(emotion) << " clip=" << (choice.mShared ? "/" : "") << choice.mName
                             << (fromData ? " (named by the response)" : "");
    }

    void World::updateNeutralGestures()
    {
        MWBase::SoundManager* sound = MWBase::Environment::get().getSoundManager();
        if (sound == nullptr)
            return;
        ++mNeutralGestureGeneration;
        mPhysics->collectNeutralGazeActors(mNeutralGesturePtrs);
        for (const Ptr& ptr : mNeutralGesturePtrs)
        {
            const bool saying = sound->sayActive(ptr);

            auto found = mNeutralGestures.find(ptr.mRef);
            if (found == mNeutralGestures.end())
            {
                if (!saying)
                    continue; // a silent actor with no hint has no state
                found = mNeutralGestures.try_emplace(ptr.mRef).first;
            }
            NeutralGestureState& state = found->second;
            state.mGeneration = mNeutralGestureGeneration;
            // A scene line or a bark just started (a conversation turn starts its gesture through the hint sink).
            if (saying && !state.mSaying)
                startNeutralGesture(ptr, state, 0, std::string());
            state.mSaying = saying;
        }
        for (auto it = mNeutralGestures.begin(); it != mNeutralGestures.end();)
        {
            if (it->second.mGeneration != mNeutralGestureGeneration)
                it = mNeutralGestures.erase(it);
            else
                ++it;
        }
    }

    void World::updateNeutralGaze()
    {
        // The neutral actors that are drawn and alive, with where they stand and who has a scene line playing; the
        // driver (neutralgaze.hpp) picks each one's target and the render side turns the bones.
        mPhysics->collectNeutralGazeActors(mNeutralGazePtrs);
        mNeutralGazeActors.clear();
        // Task 0455: the person the player talks to turns to the player.
        const NeutralDialogueSession& session = neutralDialogueSession();
        const Ptr* conversation = session.active() && !session.partner().isEmpty() ? &session.partner() : nullptr;
        for (const Ptr& ptr : mNeutralGazePtrs)
        {
            const ESM::Position pos = ptr.getRefData().getPosition();
            const vsg::dquat q = neutralActorQuaternion(pos);
            NeutralGazeActor actor;
            actor.mId = ptr.mRef;
            actor.mX = pos.pos[0];
            actor.mY = pos.pos[1];
            actor.mZ = pos.pos[2];
            actor.mQx = q.x;
            actor.mQy = q.y;
            actor.mQz = q.z;
            actor.mQw = q.w;
            actor.mSpeaking = mNeutralSceneSpeech != nullptr && mNeutralSceneSpeech->busy(ptr.mRef);
            actor.mConversation = conversation != nullptr && conversation->mRef == ptr.mRef;
            mNeutralGazeActors.push_back(actor);
        }
        const ESM::Position player = getPlayerPtr().getRefData().getPosition();
        // Task 0458: bystanders watch the conversation; the step is wall time (a conversation pauses the simulation).
        NeutralGazeConversation talk;
        if (conversation != nullptr)
        {
            talk.mActive = true;
            talk.mPartnerId = conversation->mRef;
            talk.mPartnerSpeaking = session.partnerSpeaking();
        }
        static float lastWall = MWRender::wallSeconds();
        const float wallNow = MWRender::wallSeconds();
        const double gazeDt = std::min(std::max(wallNow - lastWall, 0.f), MWRender::UnpausedClock::kMaxWallStep);
        lastWall = wallNow;
        mNeutralGaze.update(
            mNeutralGazeActors, player.pos[0], player.pos[1], player.pos[2], mNeutralGazeResults, talk, gazeDt);
        static const bool trace = std::getenv("OPENEDEN_LOOKAT_TRACE") != nullptr;
        static std::uint64_t traceFrame = 0;
        if (trace && (++traceFrame % 16) == 0)
            for (const NeutralGazeResult& result : mNeutralGazeResults)
            {
                const NeutralGazeActor& a = mNeutralGazeActors[result.mIndex];
                Log(Debug::Info) << "LOOKAT driver " << mNeutralGazePtrs[result.mIndex].getCellRef().getRefId()
                                 << " at " << a.mX << " " << a.mY << " player " << player.pos[0] << " " << player.pos[1]
                                 << " q " << a.mQx << " " << a.mQy << " " << a.mQz << " " << a.mQw << " has "
                                 << result.mHas << " yaw " << result.mYaw << " pitch " << result.mPitch << " talk "
                                 << talk.mActive << " partnerSpeaking " << talk.mPartnerSpeaking << " partner "
                                 << a.mConversation;
            }
        for (const NeutralGazeResult& result : mNeutralGazeResults)
            mRendering->getObjects().setNeutralActorGaze(
                mNeutralGazePtrs[result.mIndex], result.mHas, result.mYaw, result.mPitch);
    }

    bool World::neutralCorpseKey(const Ptr& ptr, std::string& gameId, std::uint32_t& placement) const
    {
        const CellStore* cell = ptr.getCell();
        if (cell == nullptr || !cell->isNeutral())
            return false;
        gameId = cell->neutralGameId();
        placement = static_cast<std::uint32_t>(ptr.getCellRef().getRefNum().mIndex);
        return !gameId.empty();
    }

    bool World::restoreNeutralCorpsePose(const Ptr& ptr, const std::string& gameId, std::uint32_t placement)
    {
        const NeutralCorpsePose* pose = mCorpsePoses.find(gameId, placement);
        if (pose == nullptr)
            return false;
        std::vector<std::string> names;
        std::vector<MWPhysics::RagdollBoneState> states;
        std::string message;
        if (!NeutralCorpsePoses::toStates(*pose, names, states)
            || !mRendering->getObjects().beginNeutralRagdollFrozen(ptr, names, states, message))
        {
            Log(Debug::Verbose) << "No saved corpse pose for " << ptr.getCellRef().getRefId() << ": " << message;
            return false;
        }
        Log(Debug::Info) << "Corpse pose restored for " << ptr.getCellRef().getRefId() << " (" << names.size()
                         << " bones, no ragdoll)";
        return true;
    }

    void World::trackNeutralCorpseRest(const Ptr& ptr, MWPhysics::ActorRagdollHandle handle)
    {
        // Three updates in a row with every body asleep: the pose no longer changes, so the driver's last frame is the
        // pose of the corpse. Anything that wakes it again drops the kept pose (it would be stale).
        constexpr unsigned cRestUpdates = 3;
        CorpseRest& rest = mCorpseRest[ptr.mRef];
        rest.mSeen = true;
        double pelvis[3];
        std::string gameId;
        std::uint32_t placement = 0;
        if (!mPhysics->actorRagdollAtRest(handle, pelvis))
        {
            if (rest.mCaptured && neutralCorpseKey(ptr, gameId, placement))
                mCorpsePoses.erase(gameId, placement);
            rest.mCaptured = false;
            rest.mFrames = 0;
            return;
        }
        if (rest.mCaptured || ++rest.mFrames < cRestUpdates)
            return;
        std::vector<std::string> names;
        std::vector<MWPhysics::RagdollBoneState> states;
        if (!mRendering->getObjects().neutralRagdollDrivenPose(ptr, names, states))
            return; // the driver has not drawn yet: ask again next update
        rest.mCaptured = true;
        if (neutralCorpseKey(ptr, gameId, placement) && mCorpsePoses.put(gameId, placement, names, states))
            Log(Debug::Info) << "Corpse pose kept for " << ptr.getCellRef().getRefId() << " (" << names.size()
                             << " bones)";
    }

    void World::startNeutralRagdoll(const Ptr& ptr)
    {
        // Task 0263: a corpse the pack put back from a save is drawn in the pose it lay in, with no ragdoll to fall
        // again. A death that is new (not put back) replaces whatever pose the actor had.
        std::string gameId;
        std::uint32_t placement = 0;
        if (neutralCorpseKey(ptr, gameId, placement))
        {
            if (mPhysics->takeRestoredCorpse(ptr) && restoreNeutralCorpsePose(ptr, gameId, placement))
                return;
            mCorpsePoses.erase(gameId, placement);
        }
        // The pose the actor died in, read from its bones now; an actor with no ragdoll controller (a creature, a
        // skeleton with no bone table) keeps the death clip's last pose.
        MWPhysics::ActorStartPose pose;
        if (!mRendering->getObjects().neutralRagdollStartPose(ptr, pose))
        {
            Log(Debug::Verbose) << "No ragdoll for " << ptr.getCellRef().getRefId() << ": no bone table or pose";
            return;
        }
        MWPhysics::ActorRagdollHandle handle;
        std::string message;
        if (!mPhysics->startNeutralActorRagdoll(ptr, handle, message, &pose))
        {
            Log(Debug::Verbose) << "No ragdoll for " << ptr.getCellRef().getRefId() << ": " << message;
            return;
        }
        std::array<MWPhysics::RagdollBoneState, 2 * MWPhysics::cMaxStartPoseBones> states;
        const std::span<const std::string> names = mPhysics->actorRagdollBones();
        if (names.size() > states.size() || !mPhysics->readActorRagdoll(handle, states)
            || !mRendering->getObjects().beginNeutralRagdoll(ptr, names, states, message))
        {
            Log(Debug::Verbose) << "No ragdoll for " << ptr.getCellRef().getRefId() << ": " << message;
            mPhysics->stopActorRagdoll(ptr);
            return;
        }
        Log(Debug::Info) << "Ragdoll started for " << ptr.getCellRef().getRefId();
    }

    void World::updateNeutralRagdolls()
    {
        std::array<MWPhysics::RagdollBoneState, 2 * MWPhysics::cMaxStartPoseBones> states;
        mPhysics->forEachNeutralRagdoll(
            [this, &states](const Ptr& ptr, MWPhysics::ActorRagdollHandle handle, bool alive) {
                if (!alive)
                {
                    mRendering->getObjects().endNeutralRagdoll(ptr);
                    return;
                }
                if (mPhysics->readActorRagdoll(handle, states))
                    mRendering->getObjects().setNeutralRagdollStates(ptr, states);
                trackNeutralCorpseRest(ptr, handle);
            });
        for (auto it = mCorpseRest.begin(); it != mCorpseRest.end();)
        {
            if (!it->second.mSeen)
                it = mCorpseRest.erase(it);
            else
            {
                it->second.mSeen = false;
                ++it;
            }
        }
    }

    void World::updateNavigator()
    {
        auto navigatorUpdateGuard = mNavigator->makeUpdateGuard();

        mPhysics->forEachAnimatedObject([&](const auto& pair) {
            const auto [object, changed] = pair;
            if (changed)
                updateNavigatorObject(*object, navigatorUpdateGuard.get());
        });

        for (const auto& door : mDoorStates)
            if (const auto object = mPhysics->getObject(door.first))
                updateNavigatorObject(*object, navigatorUpdateGuard.get());

        mNavigator->update(getPlayerPtr().getRefData().getPosition().asVec3(), navigatorUpdateGuard.get());
    }

    void World::updateNavigatorObject(
        const MWPhysics::Object& object, const DetourNavigator::UpdateGuard* navigatorUpdateGuard)
    {
        if (object.getShapeInstance()->mVisualCollisionType != Resource::VisualCollisionType::None)
            return;
        const MWWorld::Ptr ptr = object.getPtr();
        const DetourNavigator::ObjectShapes shapes(object.getShapeInstance(),
            DetourNavigator::ObjectTransform{ ptr.getRefData().getPosition(), ptr.getCellRef().getScale() });
        mNavigator->updateObject(
            DetourNavigator::ObjectId(&object), shapes, object.getTransform(), navigatorUpdateGuard);
    }

    MWPhysics::PhysicsSystem* World::getPhysicsSystem() const
    {
        return mPhysics.get();
    }

    const MWPhysics::RayCastingInterface* World::getRayCasting() const
    {
        return mPhysics.get();
    }

    bool World::rotateDoor(const Ptr door, MWWorld::DoorState state, float duration)
    {
        const ESM::Position& objPos = door.getRefData().getPosition();
        vsg::vec3 oldRot = objPos.asRotationVec3();
        auto newRot = oldRot;

        float minRot = door.getCellRef().getPosition().rot[2];
        float maxRot = minRot + Misc::VsgMath::inDegrees(90.f);

        float diff = duration * Misc::VsgMath::inDegrees(90.f) * (state == MWWorld::DoorState::Opening ? 1 : -1);
        float targetRot = std::clamp(oldRot.z + diff, minRot, maxRot);
        newRot.z = targetRot;
        rotateObject(door, newRot, MWBase::RotationFlag_none);

        bool reached = (targetRot == maxRot && state != MWWorld::DoorState::Idle) || targetRot == minRot;

        /// \todo should use convexSweepTest here
        bool collisionWithActor = false;
        for (auto& [ptr, point, normal] :
            mPhysics->getCollisionsPoints(door, MWPhysics::Layers::DOOR, MWPhysics::Layers::ACTOR))
        {

            if (ptr.getClass().isActor())
            {
                auto localPoint = vsg::vec3(objPos.asVec3()) - point;
                vsg::vec3 direction
                    = vsg::quat(Misc::VsgMath::makeRotateFromAxis(diff, vsg::vec3(0, 0, 1))) * localPoint - localPoint;
                Misc::VsgMath::normalizeInPlace(direction);
                mPhysics->reportCollision(point, normal);
                if (vsg::dot(direction, normal) < 0) // door is turning away from actor
                    continue;

                collisionWithActor = true;

                // Collided with actor, ask actor to try to avoid door
                if (ptr != getPlayerPtr())
                {
                    MWMechanics::AiSequence& seq = ptr.getClass().getCreatureStats(ptr).getAiSequence();
                    if (seq.getTypeId() != MWMechanics::AiPackageTypeId::AvoidDoor) // Only add it once
                        seq.stack(MWMechanics::AiAvoidDoor(door), ptr);
                }

                // we need to undo the rotation
                reached = false;
            }
        }

        // Cancel door closing sound if collision with actor is detected
        if (collisionWithActor)
        {
            const ESM::Door* ref = door.get<ESM::Door>()->mBase;

            if (state == MWWorld::DoorState::Opening)
            {
                const ESM::RefId& openSound = ref->mOpenSound;
                if (!openSound.empty()
                    && MWBase::Environment::get().getSoundManager()->getSoundPlaying(door, openSound))
                    MWBase::Environment::get().getSoundManager()->stopSound3D(door, openSound);
            }
            else if (state == MWWorld::DoorState::Closing)
            {
                const ESM::RefId& closeSound = ref->mCloseSound;
                if (!closeSound.empty()
                    && MWBase::Environment::get().getSoundManager()->getSoundPlaying(door, closeSound))
                    MWBase::Environment::get().getSoundManager()->stopSound3D(door, closeSound);
            }

            rotateObject(door, oldRot, MWBase::RotationFlag_none);
        }

        return reached;
    }

    void World::processDoors(float duration)
    {
        auto it = mDoorStates.begin();
        while (it != mDoorStates.end())
        {
            if (!mWorldScene->isCellActive(*it->first.getCell())) // || !it->first.getRefData().getBaseNode())
            {
                // The door is no longer in an active cell, or it was disabled.
                // Erase from mDoorStates, since we no longer need to move it.
                // Once we load the door's cell again (or re-enable the door), Door::insertObject will reinsert to
                // mDoorStates.
                mDoorStates.erase(it++);
            }
            else
            {
                bool reached = rotateDoor(it->first, it->second, duration);

                if (reached)
                {
                    // Mark as non-moving
                    it->first.getClass().setDoorState(it->first, MWWorld::DoorState::Idle);
                    mDoorStates.erase(it++);
                }
                else
                    ++it;
            }
        }
    }

    void World::setActorCollisionMode(const MWWorld::Ptr& ptr, bool internal, bool external)
    {
        MWPhysics::Actor* physicActor = mPhysics->getActor(ptr);
        if (physicActor && physicActor->getCollisionMode() != internal)
        {
            physicActor->enableCollisionMode(internal);
            physicActor->enableCollisionBody(external);
        }
    }

    bool World::isActorCollisionEnabled(const MWWorld::Ptr& ptr)
    {
        MWPhysics::Actor* physicActor = mPhysics->getActor(ptr);
        return physicActor && physicActor->getCollisionMode();
    }

    bool World::toggleCollisionMode()
    {
        if (mPhysics->toggleCollisionMode())
        {
            adjustPosition(getPlayerPtr(), true);
            return true;
        }

        return false;
    }

    bool World::toggleRenderMode(MWRender::RenderMode mode)
    {
        switch (mode)
        {
            case MWRender::Render_CollisionDebug:
                return mPhysics->toggleDebugRendering();
            default:
                return mRendering->toggleRenderMode(mode);
        }
    }

    void World::releaseTerrainPreload()
    {
        mWorldScene->releaseTerrainPreload();
    }

    std::string World::textureMipsCommand(const std::string& argument)
    {
        return mRendering->textureMipsCommand(argument);
    }

    bool World::spawnDebugRagdoll(const MWWorld::ConstPtr& ptr, std::string& message)
    {
        return mPhysics->spawnDebugRagdoll(ptr, message);
    }

    void World::removeDebugRagdoll()
    {
        mPhysics->removeDebugRagdoll();
    }

    void World::update(float duration, bool paused)
    {
        if (mGoToJail && !paused)
            goToJail();

        // Reset "traveling" flag - there was a frame to detect traveling.
        mPlayerTraveling = false;

        // The same thing for "in jail" flag: reset it if:
        // 1. Player was in jail
        // 2. Jailing window was closed
        if (mPlayerInJail && !mGoToJail && !MWBase::Environment::get().getWindowManager()->containsMode(MWGui::GM_Jail))
            mPlayerInJail = false;

        {
            Misc::LoadTrace::Scope trace("world.weather");
            updateWeather(duration, paused);
        }
        if (!paused)
            updateNeutralMusic(duration);
        // Task 0455: only a neutral conversation keeps people moving while the game is paused.
        MWRender::UnpausedClock::setConversationOpen(neutralDialogueSession().active());
        updateNeutralPlayerName();
        updateNeutralImageSpace();
        {
            Misc::LoadTrace::Scope trace("world.navigator.update");
            updateNavigator();
        }
        {
            Misc::LoadTrace::Scope trace("world.player.update");
            mPlayer->update(*mRendering);
        }
        mPhysics->debugDraw();
        {
            Misc::LoadTrace::Scope trace("world.scene.update");
            mWorldScene->update(duration);
        }
        {
            Misc::LoadTrace::Scope trace("world.rendering.update");
            if (mRendering->heightFogWanted())
            {
                // Task 0388: the height fog's reference is the terrain under the player.
                const Ptr player = getPlayerPtr();
                const bool exterior = player.getCell() != nullptr && player.getCell()->isExterior();
                mRendering->setHeightFogGround(exterior,
                    exterior ? getTerrainHeightAt(
                        player.getRefData().getPosition().asVec3(), player.getCell()->getCell()->getWorldSpace())
                             : 0.f);
            }
            mRendering->update(duration, paused);
        }
        {
            Misc::LoadTrace::Scope trace("world.sound.listener");
            updateSoundListener();
        }

        mSpellPreloadTimer -= duration;
        if (mSpellPreloadTimer <= 0.f)
        {
            mSpellPreloadTimer = 0.1f;
            preloadSpells();
        }

        if (mWorldScene->hasCellLoaded())
        {
            // vsgopenmw-fixme(find-my-place)
            // Task 0125: a Skyrim exterior makes this wait seconds long; the listener keeps the window answering its
            // messages (the old no-op listener did not, and the freeze monitor ended the game after 5 s).
            struct PumpingListener final : Loading::Listener
            {
                void setProgress(size_t) override { SDL_PumpEvents(); }
                void increaseProgress(size_t) override { SDL_PumpEvents(); }
                void loadingOn() override { SDL_PumpEvents(); }
            } dummy;
            Misc::LoadTrace::Scope trace("world.navigator.wait");
            mNavigator->wait(DetourNavigator::WaitConditionType::requiredTilesPresent, &dummy);
            mWorldScene->resetCellLoaded();
        }
    }

    void World::updateNeutralImageSpace()
    {
        // Task 0257: with [Game] neutral world and [Game] neutral image space effects a game pack's effects (Night Eye)
        // change the picture; otherwise nothing is made and nothing runs.
        if (!mNeutralImageSpaceTried)
        {
            mNeutralImageSpaceTried = true;
            mNeutralImageSpace = NeutralImageSpaceDriver::make();
        }
        if (mNeutralImageSpace)
            mNeutralImageSpace->update(*mRendering);
    }

    void World::updateNeutralPlayerName()
    {
        // Task 0228: with [Game] neutral world the name a game pack's player chose goes into his record.
        if (!mNeutralPlayerNameTried)
        {
            mNeutralPlayerNameTried = true;
            mNeutralPlayerName = NeutralPlayerNameDriver::make();
        }
        if (mNeutralPlayerName)
            mNeutralPlayerName->update();
    }

    void World::updateNeutralMusic(float duration)
    {
        // Task 0209: with [Game] neutral world and a game pack whose music is on, the pack's music type for the
        // player's place; otherwise nothing is made and nothing runs (the check is one bool).
        if (!mNeutralMusicTried)
        {
            mNeutralMusicTried = true;
            mNeutralMusic = NeutralMusicDriver::make();
        }
        if (mNeutralMusic)
            mNeutralMusic->update(duration, getPlayerPtr(), getTimeStamp().getHour());
    }

    void World::updatePhysics(float duration, bool paused)
    {
        if (!paused)
            doPhysics(duration);
        else if (Settings::game().mNeutralActorLookAt.get() && neutralDialogueSession().active())
        {
            // Task 0455: a conversation box pauses the simulation, and the look-at must go on in front of it (the
            // partner turns to the player). Nothing else of doPhysics runs.
            updateNeutralGaze();
        }
    }

    void World::preloadSpells()
    {
        const ESM::RefId& selectedSpell = MWBase::Environment::get().getWindowManager()->getSelectedSpell();
        if (!selectedSpell.empty())
        {
            const ESM::Spell* spell = mStore.get<ESM::Spell>().search(selectedSpell);
            if (spell)
                preloadEffects(&spell->mEffects);
        }
        const MWWorld::Ptr& selectedEnchantItem
            = MWBase::Environment::get().getWindowManager()->getSelectedEnchantItem();
        if (!selectedEnchantItem.isEmpty())
        {
            const ESM::RefId& enchantId = selectedEnchantItem.getClass().getEnchantment(selectedEnchantItem);
            if (!enchantId.empty())
            {
                const ESM::Enchantment* ench = mStore.get<ESM::Enchantment>().search(enchantId);
                if (ench)
                    preloadEffects(&ench->mEffects);
            }
        }
        const MWWorld::Ptr& selectedWeapon = MWBase::Environment::get().getWindowManager()->getSelectedWeapon();
        if (!selectedWeapon.isEmpty())
        {
            const ESM::RefId& enchantId = selectedWeapon.getClass().getEnchantment(selectedWeapon);
            if (!enchantId.empty())
            {
                const ESM::Enchantment* ench = mStore.get<ESM::Enchantment>().search(enchantId);
                if (ench && ench->mData.mType == ESM::Enchantment::WhenStrikes)
                    preloadEffects(&ench->mEffects);
            }
        }
    }

    void World::updateSoundListener()
    {
        const MWRender::Camera* camera = mRendering->getCamera();
        const auto& player = getPlayerPtr();
        const ESM::Position& refpos = player.getRefData().getPosition();
        vsg::vec3 listenerPos, up, forward;
        vsg::dquat listenerOrient;

        if (isFirstPerson() || Settings::sound().mCameraListener)
            listenerPos = vsg::vec3(camera->getPosition());
        else
            listenerPos = vsg::vec3(refpos.asVec3()) + vsg::vec3(0, 0, 1.85f * mPhysics->getHalfExtents(player).z);

        if (isFirstPerson() || Settings::sound().mCameraListener)
            listenerOrient = camera->getOrient();
        else
            listenerOrient = Misc::VsgMath::makeRotateFromAxis(refpos.rot[1], vsg::vec3(0, -1, 0))
                * Misc::VsgMath::makeRotateFromAxis(refpos.rot[0], vsg::vec3(-1, 0, 0))
                * Misc::VsgMath::makeRotateFromAxis(refpos.rot[2], vsg::vec3(0, 0, -1));

        forward = vsg::quat(listenerOrient) * vsg::vec3(0, 1, 0);
        up = vsg::quat(listenerOrient) * vsg::vec3(0, 0, 1);

        bool underwater = isUnderwater(player.getCell(), vsg::vec3(camera->getPosition()));

        MWBase::Environment::get().getSoundManager()->setListenerPosDir(listenerPos, forward, up, underwater);
    }

    void World::updateFocusObject()
    {
        auto wm = MWBase::Environment::get().getWindowManager();
        if (wm->isGuiMode() && !wm->getWorldMouseOver())
        {
            wm->setFocusObject({});
            return;
        }
        try
        {
            // inform the GUI about focused object
            MWWorld::Ptr object = getFocusObject();

            // retrieve the object's top point's screen position so we know where to place the floating label
            if (!object.isEmpty())
            {
                vsg::dbox bb = mPhysics->getBoundingBox(object);
                if (!Misc::VsgMath::valid(bb))
                {
                    auto vsgBb = mRendering->getBoundingBox(object);
                    bb = vsg::dbox(vsg::dvec3(vsg::vec3(vsgBb.min.x, vsgBb.min.y, vsgBb.min.z)),
                        vsg::dvec3(vsg::vec3(vsgBb.max.x, vsgBb.max.y, vsgBb.max.z)));
                }
                const vsg::vec2 pos = mRendering->getScreenCoords(bb);
                MWBase::Environment::get().getWindowManager()->setFocusObjectScreenCoords(pos.x, pos.y);
            }

            MWBase::Environment::get().getWindowManager()->setFocusObject(object);
        }
        catch (std::exception& e)
        {
            Log(Debug::Error) << "Error updating focus object: " << e.what();
        }
    }

    MWWorld::Ptr World::getFocusObject(float maxDistance, bool ignorePlayer)
    {
        const float camDist = mRendering->getCamera()->getCameraDistance();
        maxDistance += camDist;
        MWWorld::Ptr focusObject;
        MWRender::RenderManager::RayResult rayToObject;

        float x = 0.5f;
        float y = 0.5f;
        if (MWBase::Environment::get().getWindowManager()->isGuiMode())
            MWBase::Environment::get().getWindowManager()->getMousePosition(x, y);

        rayToObject = mRendering->castCameraToViewportRay(x, y, maxDistance, ignorePlayer);
        focusObject = rayToObject.mHitObject;
        if (focusObject.isEmpty() && rayToObject.mHitRefnum.isSet())
            focusObject = MWBase::Environment::get().getWorldModel()->getPtr(rayToObject.mHitRefnum);
        if (rayToObject.mHit)
            mDistanceToFocusObject = (rayToObject.mRatio * maxDistance) - camDist;
        else
            mDistanceToFocusObject = -1;
        // Task 0275: a developer aid that tells what the rendered ray hit (OPENEDEN_FOCUS_TRACE=1), for the activate
        // key's pick of an actor behind an obstacle.
        static const bool focusTrace = [] {
            const char* text = std::getenv("OPENEDEN_FOCUS_TRACE");
            return text != nullptr && *text != 0 && *text != '0';
        }();
        if (focusTrace && !MWBase::Environment::get().getWindowManager()->isGuiMode())
            Log(Debug::Info) << "FOCUS render ray: eye " << mRendering->getCamera()->getPosition().x << ","
                             << mRendering->getCamera()->getPosition().y << ","
                             << mRendering->getCamera()->getPosition().z << " pitch "
                             << mRendering->getCamera()->getPitch() << " yaw " << mRendering->getCamera()->getYaw()
                             << " max " << maxDistance << " camera " << camDist << " hit " << rayToObject.mHit
                             << " object "
                             << (focusObject.isEmpty() ? std::string("none")
                                                       : focusObject.getCellRef().getRefId().toDebugString())
                             << " distance " << mDistanceToFocusObject;
        // Task 0233: a neutral furniture is also picked by its bounds, because a cooking pot or a fire spit is mostly
        // rail and wire and a ray aimed at it passes through (neutralpick.hpp). Only with the neutral inventory on.
        if (rayToObject.mHit && Settings::game().mNeutralInventory.get())
        {
            const vsg::dvec3 origin = mRendering->getCamera()->getPosition();
            const vsg::dvec3 toHit = vsg::dvec3(rayToObject.mHitPointWorld) - origin;
            const double hitDistance = std::sqrt(toHit.x * toHit.x + toHit.y * toHit.y + toHit.z * toHit.z);
            if (hitDistance > 1e-6)
            {
                const vsg::dvec3 direction = toHit * (1.0 / hitDistance);
                const bool hitCanBeActivated = !focusObject.isEmpty() && focusObject.getClass().hasToolTip(focusObject);
                double bestEntry = std::numeric_limits<double>::infinity();
                Ptr best;
                for (CellStore* cellstore : mWorldScene->getActiveCells())
                    cellstore->forEachNeutralRefMutable([&](LiveCellRef<NeutralBase>& live) {
                        const NeutralBase& base = *live.mBase;
                        if (base.mKind != openeden::sdk::game::ObjectKind::Furniture || !base.mCollision.hasBounds)
                            return;
                        const Ptr candidate(&live, cellstore);
                        if (!candidate.getRefData().isEnabled())
                            return;
                        const ESM::Position& position = candidate.getRefData().getPosition();
                        const auto box = rayOrientedBox(origin, direction, maxDistance,
                            vsg::dvec3(
                                base.mCollision.boundsMin.x, base.mCollision.boundsMin.y, base.mCollision.boundsMin.z),
                            vsg::dvec3(
                                base.mCollision.boundsMax.x, base.mCollision.boundsMax.y, base.mCollision.boundsMax.z),
                            vsg::dvec3(position.pos[0], position.pos[1], position.pos[2]),
                            Misc::Convert::makeOsgQuat(position), candidate.getCellRef().getScale());
                        if (box && box->mEntry < bestEntry && boxBeatsRenderHit(*box, hitDistance, hitCanBeActivated))
                        {
                            bestEntry = box->mEntry;
                            best = candidate;
                        }
                    });
                if (!best.isEmpty())
                {
                    focusObject = best;
                    mDistanceToFocusObject = static_cast<float>(bestEntry - camDist);
                }
            }
        }
        pickNeutralActorBehindObstacle(focusObject, rayToObject.mHit, rayToObject.mHitPointWorld, maxDistance, camDist);
        return focusObject;
    }

    void World::pickNeutralActorBehindObstacle(
        Ptr& focusObject, bool rayHit, const vsg::vec3& hitPoint, float maxDistance, float camDist)
    {
        // Task 0275: a living neutral actor the camera ray crosses is picked by a box round its feet when the rendered
        // ray ended on something that cannot be activated (or on nothing), and its head is in clear view of the eye
        // (neutralpick.hpp: a counter is lower than the eye, a wall is not). Only with the neutral inventory on, and
        // only for the crosshair (not the mouse in a window).
        if (!Settings::game().mNeutralInventory.get() || mPlayer == nullptr
            || MWBase::Environment::get().getWindowManager()->isGuiMode())
            return;
        const bool hitCanBeActivated = !focusObject.isEmpty() && focusObject.getClass().hasToolTip(focusObject);
        if (hitCanBeActivated)
            return;
        static const bool focusTrace = [] {
            const char* text = std::getenv("OPENEDEN_FOCUS_TRACE");
            return text != nullptr && *text != 0 && *text != '0';
        }();
        const vsg::dvec3 origin = mRendering->getCamera()->getPosition();
        // the ray's direction: through the hit point, else the camera's forward
        vsg::dvec3 direction = vsg::dquat(mRendering->getCamera()->getOrient()) * vsg::dvec3(0.0, 1.0, 0.0);
        if (rayHit)
        {
            const vsg::dvec3 toHit = vsg::dvec3(hitPoint) - origin;
            const double length = std::sqrt(toHit.x * toHit.x + toHit.y * toHit.y + toHit.z * toHit.z);
            if (length > 1e-6)
                direction = toHit * (1.0 / length);
        }
        double bestEntry = std::numeric_limits<double>::infinity();
        Ptr best;
        for (CellStore* cellstore : mWorldScene->getActiveCells())
            cellstore->forEachNeutralRefMutable([&](LiveCellRef<NeutralBase>& live) {
                if (live.mBase->mKind != openeden::sdk::game::ObjectKind::Actor)
                    return;
                const Ptr candidate(&live, cellstore);
                if (!candidate.getRefData().isEnabled() || !candidate.getClass().hasToolTip(candidate))
                    return;
                const ESM::Position& position = candidate.getRefData().getPosition();
                const NeutralActorBox actorBox = neutralActorBox(candidate.getCellRef().getScale());
                const vsg::dvec3 feet(position.pos[0], position.pos[1], position.pos[2]);
                const auto box = rayOrientedBox(origin, direction, maxDistance, actorBox.mMin, actorBox.mMax, feet,
                    vsg::dquat(0.0, 0.0, 0.0, 1.0), 1.0);
                if (!box || box->mEntry >= bestEntry)
                    return;
                const vsg::dvec3 head = feet + actorBox.mHead;
                const bool clear = !mPhysics->neutralLineBlocked(
                    vsg::vec3(static_cast<float>(origin.x), static_cast<float>(origin.y), static_cast<float>(origin.z)),
                    vsg::vec3(static_cast<float>(head.x), static_cast<float>(head.y), static_cast<float>(head.z)));
                if (focusTrace)
                    Log(Debug::Info) << "FOCUS actor box " << candidate.getCellRef().getRefId().toDebugString()
                                     << " entry " << box->mEntry << " head clear " << clear;
                if (actorBeatsRenderHit(hitCanBeActivated, clear))
                {
                    bestEntry = box->mEntry;
                    best = candidate;
                }
            });
        if (!best.isEmpty())
        {
            focusObject = best;
            mDistanceToFocusObject = static_cast<float>(bestEntry - camDist);
        }
    }

    bool World::castRenderingRay(MWPhysics::RayCastingResult& res, const vsg::vec3& from, const vsg::vec3& to,
        bool ignorePlayer, bool ignoreActors, std::span<const MWWorld::Ptr> ignoreList)
    {
        auto rayRes = mRendering->castRay(from, to, ignorePlayer, ignoreActors);
        res.mHit = rayRes.mHit;
        res.mHitPos = rayRes.mHitPointWorld;
        res.mHitNormal = rayRes.mHitNormalWorld;
        res.mHitObject = rayRes.mHitObject;
        if (res.mHitObject.isEmpty() && rayRes.mHitRefnum.isSet())
            res.mHitObject = MWBase::Environment::get().getWorldModel()->getPtr(rayRes.mHitRefnum);
        return res.mHit;
    }

    bool World::isCellExterior() const
    {
        const CellStore* currentCell = mWorldScene->getCurrentCell();
        if (currentCell)
        {
            return currentCell->getCell()->isExterior();
        }
        return false;
    }

    bool World::isCellQuasiExterior() const
    {
        const CellStore* currentCell = mWorldScene->getCurrentCell();
        if (currentCell)
        {
            return currentCell->getCell()->isQuasiExterior();
        }
        return false;
    }

    ESM::RefId World::getCurrentWorldspace() const
    {
        const CellStore* cellStore = mWorldScene->getCurrentCell();
        if (cellStore)
            return cellStore->getCell()->getWorldSpace();
        return ESM::Cell::sDefaultWorldspaceId;
    }

    const std::vector<MWWorld::Weather>& World::getAllWeather() const
    {
        return mWeatherManager->getAllWeather();
    }

    MWRender::PostProcess* World::getPostProcess()
    {
        return mRendering->getPostProcess();
    }

    int World::getCurrentWeatherScriptId() const
    {
        return mWeatherManager->getWeather().mScriptId;
    }

    const MWWorld::Weather& World::getCurrentWeather() const
    {
        return mWeatherManager->getWeather();
    }

    const MWWorld::Weather* World::getWeather(size_t index) const
    {
        return mWeatherManager->getWeather(index);
    }

    const MWWorld::Weather* World::getWeather(const ESM::RefId& id) const
    {
        return mWeatherManager->getWeather(id);
    }

    int World::getNextWeatherScriptId() const
    {
        auto next = mWeatherManager->getNextWeather();
        if (next == nullptr)
            return -1;

        return next->mScriptId;
    }

    const MWWorld::Weather* World::getNextWeather() const
    {
        return mWeatherManager->getNextWeather();
    }

    float World::getWeatherTransition() const
    {
        return mWeatherManager->getTransitionFactor();
    }

    unsigned int World::getNightDayMode() const
    {
        return mWeatherManager->getNightDayMode();
    }

    void World::changeWeather(const ESM::RefId& region, const unsigned int id)
    {
        mWeatherManager->changeWeather(region, id);
    }

    void World::changeWeather(const ESM::RefId& region, const ESM::RefId& id)
    {
        mWeatherManager->changeWeather(region, id);
    }

    void World::modRegion(const ESM::RefId& regionid, const std::vector<uint8_t>& chances)
    {
        mWeatherManager->modRegion(regionid, chances);
    }

    struct GetDoorMarkerVisitor
    {
        std::vector<World::DoorMarker>& mOut;

        bool operator()(const MWWorld::Ptr& ptr)
        {
            MWWorld::LiveCellRef<ESM::Door>& ref = *static_cast<MWWorld::LiveCellRef<ESM::Door>*>(ptr.getBase());

            if (!ref.mData.isEnabled() || ref.isDeleted())
                return true;

            if (ref.mRef.getTeleport())
            {
                World::DoorMarker newMarker;
                newMarker.name = MWWorld::getDoorDestination(ref);
                newMarker.dest = ref.mRef.getDestCell();

                ESM::Position pos = ref.mData.getPosition();

                newMarker.x = pos.pos[0];
                newMarker.y = pos.pos[1];
                mOut.push_back(std::move(newMarker));
            }
            return true;
        }
    };

    void World::getDoorMarkers(CellStore& cell, std::vector<World::DoorMarker>& out)
    {
        GetDoorMarkerVisitor visitor{ out };
        cell.forEachType<ESM::Door>(visitor);
    }

    void World::setWaterHeight(const float height)
    {
        mPhysics->setWaterHeight(height);
        mRendering->setWaterHeight(height);
    }

    bool World::toggleWater()
    {
        return mRendering->toggleRenderMode(MWRender::Render_Water);
    }

    bool World::toggleWorld()
    {
        return mRendering->toggleRenderMode(MWRender::Render_Scene);
    }

    bool World::toggleBorders()
    {
        return mRendering->toggleBorders();
    }

    void World::PCDropped(const Ptr& item)
    {
        const auto& script = item.getClass().getScript(item);

        // Set OnPCDrop Variable on item's script, if it has a script with that variable declared
        if (!script.empty())
            item.getRefData().getLocals().setVarByInt(script, "onpcdrop", 1);
    }

    MWWorld::Ptr World::placeObject(const MWWorld::Ptr& object, float cursorX, float cursorY, int amount, bool copy)
    {
        const float maxDist = 200.f;

        auto result = mRendering->castCameraToViewportRay(cursorX, cursorY, maxDist, true, true);

        CellStore* cell = getPlayerPtr().getCell();

        ESM::Position pos = getPlayerPtr().getRefData().getPosition();
        if (result.mHit)
        {
            pos.pos[0] = result.mHitPointWorld.x;
            pos.pos[1] = result.mHitPointWorld.y;
            pos.pos[2] = result.mHitPointWorld.z;
        }
        // We want only the Z part of the player's rotation
        pos.rot[0] = 0;
        pos.rot[1] = 0;

        // copy the object and set its count
        Ptr dropped
            = copy ? copyObjectToCell(object, cell, pos, amount, true) : moveObjectToCell(object, cell, pos, true);

        // only the player place items in the world, so no need to check actor
        PCDropped(dropped);

        return dropped;
    }

    bool World::canPlaceObject(float cursorX, float cursorY)
    {
        const float maxDist = 200.f;
        auto result = mRendering->castCameraToViewportRay(cursorX, cursorY, maxDist, true, true);

        if (result.mHit)
        {
            // A hit with no normal (a triangle with no area, which OSG's intersector never reported) is not a surface
            // to place on; acos of NaN would otherwise compare false and accept it.
            const vsg::vec3& normal = result.mHitNormalWorld;
            if (!(vsg::length2(normal) > 0.f) || !std::isfinite(normal.x) || !std::isfinite(normal.y)
                || !std::isfinite(normal.z))
                return false;
            // check if the wanted position is on a flat surface, and not e.g. against a vertical wall
            if (std::acos(vsg::dot(Misc::VsgMath::divide(result.mHitNormalWorld, vsg::length(result.mHitNormalWorld)),
                    vsg::vec3(0, 0, 1)))
                >= Misc::VsgMath::inDegrees(30.f))
                return false;

            return true;
        }
        else
            return false;
    }

    Ptr World::copyObjectToCell(const ConstPtr& object, CellStore* cell, ESM::Position pos, int count, bool adjustPos)
    {
        if (!cell)
            throw std::runtime_error("copyObjectToCell(): cannot copy object to null cell");
        if (cell->isExterior())
        {
            const ESM::ExteriorCellLocation index
                = ESM::positionToExteriorCellLocation(pos.pos[0], pos.pos[1], cell->getCell()->getWorldSpace());
            cell = &mWorldModel.getExterior(index);
        }

        MWWorld::Ptr dropped = object.getClass().copyToCell(object, *cell, pos, count);

        initObjectInCell(dropped, *cell, adjustPos);

        return dropped;
    }

    Ptr World::moveObjectToCell(const Ptr& object, CellStore* cell, ESM::Position pos, bool adjustPos)
    {
        if (!cell)
            throw std::runtime_error("moveObjectToCell(): cannot move object to null cell");
        if (cell->isExterior())
        {
            const ESM::ExteriorCellLocation index
                = ESM::positionToExteriorCellLocation(pos.pos[0], pos.pos[1], cell->getCell()->getWorldSpace());
            cell = &mWorldModel.getExterior(index);
        }

        MWWorld::Ptr dropped = object.getClass().moveToCell(object, *cell, pos);

        initObjectInCell(dropped, *cell, adjustPos);

        return dropped;
    }

    void World::initObjectInCell(const Ptr& object, CellStore& cell, bool adjustPos)
    {
        if (mWorldScene->isCellActive(cell))
        {
            if (object.getRefData().isEnabled())
            {
                mWorldScene->addObjectToScene(object);
            }
            const auto& script = object.getClass().getScript(object);
            if (!script.empty())
            {
                mLocalScripts.add(script, object);
            }
            addContainerScripts(object, &cell);
        }

        if (!object.getClass().isActor() && adjustPos /* && dropped.getRefData().getBaseNode()*/)
        {
            // Adjust position so the location we wanted ends up in the middle of the object bounding box
            auto bb = mRendering->getBoundingBox(object);
            if (bb.valid())
            {
                ESM::Position pos = object.getRefData().getPosition();
                bb = vsg::box(bb.min - pos.asVec3(), bb.max - pos.asVec3());
                vsg::vec3 adjust((bb.min.x + bb.max.x) / 2, (bb.min.y + bb.max.y) / 2, bb.min.z);
                pos.pos[0] -= adjust.x;
                pos.pos[1] -= adjust.y;
                pos.pos[2] -= adjust.z;
                moveObject(object, pos.asVec3());
            }
        }
    }

    MWWorld::Ptr World::dropObjectOnGround(const Ptr& actor, const Ptr& object, int amount, bool copy)
    {
        MWWorld::CellStore* cell = actor.getCell();

        ESM::Position pos = actor.getRefData().getPosition();
        // We want only the Z part of the actor's rotation
        pos.rot[0] = 0;
        pos.rot[1] = 0;

        vsg::vec3 orig = pos.asVec3();
        orig.z += 20;
        vsg::vec3 dir(0, 0, -1);

        float len = 1000000.0;

        auto result = mRendering->castRay(orig, orig + dir * len, true, true);
        if (result.mHit)
            pos.pos[2] = result.mHitPointWorld.z;

        // copy the object and set its count
        Ptr dropped
            = copy ? copyObjectToCell(object, cell, pos, amount, true) : moveObjectToCell(object, cell, pos, true);

        if (actor == mPlayer->getPlayer()) // Only call if dropped by player
            PCDropped(dropped);
        return dropped;
    }

    void World::processChangedSettings(const Settings::CategorySettingVector& settings)
    {
        mRendering->processChangedSettings(settings);
    }

    bool World::isFlying(const MWWorld::Ptr& ptr) const
    {
        if (!ptr.getClass().isActor())
            return false;

        const MWMechanics::CreatureStats& stats = ptr.getClass().getCreatureStats(ptr);

        if (stats.isDead())
            return false;

        const bool isPlayer = ptr == getPlayerConstPtr();
        if (!(isPlayer && mGodMode)
            && stats.getMagicEffects().getOrDefault(ESM::MagicEffect::Paralyze).getModifier() > 0)
            return false;

        if (ptr.getClass().canFly(ptr))
            return true;

        if (stats.getMagicEffects().getOrDefault(ESM::MagicEffect::Levitate).getMagnitude() > 0
            && isLevitationEnabled())
            return true;

        const MWPhysics::Actor* actor = mPhysics->getActor(ptr);
        if (!actor)
            return true;

        return false;
    }

    bool World::isSlowFalling(const MWWorld::Ptr& ptr) const
    {
        if (!ptr.getClass().isActor())
            return false;

        const MWMechanics::CreatureStats& stats = ptr.getClass().getCreatureStats(ptr);
        if (stats.getMagicEffects().getOrDefault(ESM::MagicEffect::SlowFall).getMagnitude() > 0)
            return true;

        return false;
    }

    bool World::isSubmerged(const MWWorld::ConstPtr& object) const
    {
        return isUnderwater(object, 1.0f / mSwimHeightScale);
    }

    bool World::isSwimming(const MWWorld::ConstPtr& object) const
    {
        return isUnderwater(object, mSwimHeightScale);
    }

    bool World::isWading(const MWWorld::ConstPtr& object) const
    {
        const float kneeDeep = 0.25f;
        return isUnderwater(object, kneeDeep);
    }

    bool World::isUnderwater(const MWWorld::ConstPtr& object, const float heightRatio) const
    {
        vsg::vec3 pos(object.getRefData().getPosition().asVec3());

        pos.z += heightRatio * 2 * mPhysics->getRenderingHalfExtents(object).z;

        const CellStore* currCell = object.isInCell()
            ? object.getCell()
            : nullptr; // currCell == nullptr should only happen for player, during initial startup

        return isUnderwater(currCell, pos);
    }

    bool World::isUnderwater(const MWWorld::CellStore* cell, const vsg::vec3& pos) const
    {
        if (!cell)
            return false;

        if (!(cell->getCell()->hasWater()))
        {
            return false;
        }
        return pos.z < cell->getWaterLevel();
    }

    bool World::isWaterWalkingCastableOnTarget(const MWWorld::ConstPtr& target) const
    {
        const MWWorld::CellStore* cell = target.getCell();
        if (!cell->getCell()->hasWater())
            return true;

        float waterlevel = cell->getWaterLevel();

        // SwimHeightScale affects the upper z position an actor can swim to
        // while in water. Based on observation from the original engine,
        // the upper z position you get with a +1 SwimHeightScale is the depth
        // limit for being able to cast water walking on an underwater target.
        if (isUnderwater(target, mSwimHeightScale + 1)
            || (isUnderwater(cell, target.getRefData().getPosition().asVec3())
                && !mPhysics->canMoveToWaterSurface(target, waterlevel)))
            return false; // not castable if too deep or if not enough room to move actor to surface
        else
            return true;
    }

    bool World::isOnGround(const MWWorld::Ptr& ptr) const
    {
        return mPhysics->isOnGround(ptr);
    }

    void World::togglePOV(bool force)
    {
        mRendering->getCamera()->toggleViewMode(force);
    }

    bool World::isFirstPerson() const
    {
        return mRendering->getCamera()->getMode() == MWRender::Camera::Mode::FirstPerson;
    }

    bool World::isPreviewModeEnabled() const
    {
        return mRendering->getCamera()->getMode() == MWRender::Camera::Mode::Preview;
    }

    bool World::toggleVanityMode(bool enable)
    {
        return mRendering->getCamera()->toggleVanityMode(enable);
    }

    void World::disableDeferredPreviewRotation()
    {
        mRendering->getCamera()->disableDeferredPreviewRotation();
    }

    void World::applyDeferredPreviewRotationToPlayer(float dt)
    {
        mRendering->getCamera()->applyDeferredPreviewRotationToPlayer(dt);
    }

    /*
    MWRender::Camera* World::getCamera()
    {
        return mRendering->getCamera();
    }
    */

    bool World::vanityRotateCamera(const float* rot)
    {
        auto* camera = mRendering->getCamera();
        if (!camera->isVanityOrPreviewModeEnabled())
            return false;

        camera->setPitch(camera->getPitch() + rot[0]);
        camera->setYaw(camera->getYaw() + rot[2]);
        return true;
    }

    void World::saveLoaded(const ESM::ESMReader& reader)
    {
        mStore.rebuildIdsIndex();
        mStore.validateDynamic();
        mTimeManager->setup(mGlobalVariables);
        mProjectileManager->saveLoaded(reader);
        restoreNeutralSave();
    }

    bool World::writesNeutralSave() const
    {
        return mStore.hasNeutralStubs() && Settings::game().mNeutralSaves.get();
    }

    void World::writeNeutralSave(ESM::ESMWriter& writer) const
    {
        NeutralSaveState state;
        mWorldModel.collectNeutralSave(state, getPlayerConstPtr().getCell());
        // Task 0202: the counter of the ids of created objects (1: none was ever made, which keeps version 1 bytes)
        const std::uint32_t createdCounter = MWBase::Environment::get().getExtensionManager()->neutralCreatedCounter();
        state.mNextCreatedIndex = createdCounter > 1 ? createdCounter : 0;
        state.mCorpsePoses = mCorpsePoses.collect(); // task 0263
        std::size_t changed = 0;
        for (const NeutralSavedCell& cell : state.mCells)
            changed += cell.mObjects.size();
        Log(Debug::Info) << "Neutral save: " << state.mCells.size() << " cells with changes, " << changed
                         << " changed objects, " << state.mUnlocked.size() << " opened locks, " << state.mKeys.size()
                         << " keys, " << state.mCorpsePoses.size() << " corpse poses";
        const std::vector<std::byte> bytes = encodeNeutralSave(std::move(state));
        writer.startRecord(kNeutralSaveRecord);
        writer.startSubRecord("NWDA");
        writer.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        writer.endRecord("NWDA");
        writer.endRecord(kNeutralSaveRecord);
    }

    void World::restoreNeutralSave()
    {
        if (!Settings::game().mNeutralWorld.get())
        {
            mNeutralSaveBytes.clear();
            return;
        }
        NeutralWorld::NeutralWorldStore* neutral
            = MWBase::Environment::get().getExtensionManager()->neutralWorldStore();
        if (neutral == nullptr || !mStore.hasNeutralStubs())
        {
            mNeutralSaveBytes.clear();
            return;
        }
        if (mNeutralSaveBytes.empty())
            throw std::runtime_error("The save holds no neutral world record, so the player's cell is unknown");
        NeutralSaveState state;
        std::string error;
        const bool ok = decodeNeutralSave(mNeutralSaveBytes, state, error);
        mNeutralSaveBytes.clear();
        if (!ok)
            throw std::runtime_error("The save's neutral world record is damaged: " + error);
        mCorpsePoses.load(state.mCorpsePoses); // task 0263: the poses of the corpses the pack puts back
        const WorldModel::NeutralSaveRestore restored = mWorldModel.restoreNeutralSave(state, *neutral);
        for (const std::string& warning : restored.mWarnings)
            Log(Debug::Warning) << warning;
        Log(Debug::Info) << "Neutral world restored: " << restored.mCells << " cells with changes, "
                         << restored.mObjects << " changed objects (" << restored.mMissing
                         << " no longer in the game), " << state.mUnlocked.size() << " opened locks, "
                         << state.mKeys.size() << " keys, " << restored.mCreated << " created objects, "
                         << restored.mRelocated << " moved into other cells";
        // Task 0202: queued operations and fades belong to the world that is gone; the counter is the save's
        MWBase::Environment::get().getExtensionManager()->resetNeutralObjects(state.mNextCreatedIndex);
        if (restored.mPlayerCell == nullptr)
            throw std::runtime_error("The player's cell cannot be restored: " + restored.mError);
        mPlayer->setCell(restored.mPlayerCell);
    }

    void World::setupPlayer()
    {
        const ESM::NPC* player = mStore.get<ESM::NPC>().find(ESM::RefId::stringRefId("Player"));
        if (!mPlayer)
            mPlayer = std::make_unique<MWWorld::Player>(player);
        else
        {
            // Remove the old CharacterController
            MWBase::Environment::get().getMechanicsManager()->remove(getPlayerPtr(), true);
            mNavigator->removeAgent(getPathfindingAgentBounds(getPlayerConstPtr()));
            mPhysics->remove(getPlayerPtr());
            MWBase::Environment::get().getLuaManager()->objectRemovedFromScene(getPlayerPtr());

            mPlayer->set(player);
        }

        Ptr ptr = mPlayer->getPlayer();
        mRendering->setupPlayer(ptr);
        MWBase::Environment::get().getLuaManager()->setupPlayer(ptr);
    }

    void World::renderPlayer()
    {
        MWBase::Environment::get().getMechanicsManager()->remove(getPlayerPtr(), true);

        MWWorld::Ptr player = getPlayerPtr();

        mRendering->renderPlayer(player);

        scaleObject(player, player.getCellRef().getScale(), true); // apply race height
        rotateObject(player, vsg::vec3(), MWBase::RotationFlag_inverseOrder | MWBase::RotationFlag_adjust);

        MWBase::Environment::get().getMechanicsManager()->add(getPlayerPtr());
        MWBase::Environment::get().getWindowManager()->watchActor(getPlayerPtr());

        mPhysics->remove(getPlayerPtr());
        mPhysics->addActor(getPlayerPtr(), getPlayerPtr().getClass().getCorrectedModel(getPlayerPtr()));

        MWBase::Environment::get().getExtensionManager()->playerRebuilt(getPlayerPtr());

        applyLoopingParticles(player);

        const DetourNavigator::AgentBounds agentBounds = getPathfindingAgentBounds(getPlayerConstPtr());
        if (!mNavigator->addAgent(agentBounds))
            Log(Debug::Warning) << "Player agent bounds are not supported by navigator: " << agentBounds;
    }

    int World::canRest() const
    {
        int result = 0;

        CellStore* currentCell = mWorldScene->getCurrentCell();

        Ptr player = mPlayer->getPlayer();

        const MWPhysics::Actor* actor = mPhysics->getActor(player);
        if (!actor)
            throw std::runtime_error("can't find player");

        const vsg::vec3 playerPos(player.getRefData().getPosition().asVec3());
        if (isUnderwater(currentCell, playerPos) || isWalkingOnWater(player))
            result |= Rest_PlayerIsUnderwater;

        float fallHeight = player.getClass().getCreatureStats(player).getFallHeight();
        float epsilon = 1e-4f;
        if ((actor->getCollisionMode() && (!mPhysics->isOnSolidGround(player) || fallHeight >= epsilon))
            || isFlying(player))
            result |= Rest_PlayerIsInAir;

        if (mPlayer->enemiesNearby())
            result |= Rest_EnemiesAreNearby;

        if (!currentCell->getCell()->noSleep() && !player.getClass().getNpcStats(player).isWerewolf())
            result |= Rest_CanSleep;

        return result;
    }

    MWAnim::Object* World::getAnimation(const MWWorld::Ptr& ptr)
    {
        auto* animation = mRendering->getObject(ptr);
        /*
        if(!animation) {
            mWorldScene->removeFromPagedRefs(ptr);
            animation = mRendering->getAnimation(ptr);
            if(animation)
                mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
        }
        */
        return animation;
    }

    const MWAnim::Object* World::getAnimation(const MWWorld::ConstPtr& ptr) const
    {
        return mRendering->getObject(ptr);
    }

    void World::activateDoor(const MWWorld::Ptr& door)
    {
        auto state = door.getClass().getDoorState(door);
        switch (state)
        {
            case MWWorld::DoorState::Idle:
                if (door.getRefData().getPosition().rot[2] == door.getCellRef().getPosition().rot[2])
                    state = MWWorld::DoorState::Opening; // if closed, then open
                else
                    state = MWWorld::DoorState::Closing; // if open, then close
                break;
            case MWWorld::DoorState::Closing:
                state = MWWorld::DoorState::Opening; // if closing, then open
                break;
            case MWWorld::DoorState::Opening:
            default:
                state = MWWorld::DoorState::Closing; // if opening, then close
                break;
        }
        door.getClass().setDoorState(door, state);
        mDoorStates[door] = state;
    }

    void World::activateDoor(const Ptr& door, MWWorld::DoorState state)
    {
        door.getClass().setDoorState(door, state);
        mDoorStates[door] = state;
        if (state == MWWorld::DoorState::Idle)
        {
            mDoorStates.erase(door);
            rotateDoor(door, state, 1);
        }
    }

    bool World::getPlayerStandingOn(const MWWorld::ConstPtr& object)
    {
        MWWorld::Ptr player = getPlayerPtr();
        return mPhysics->isActorStandingOn(player, object);
    }

    bool World::getActorStandingOn(const MWWorld::ConstPtr& object)
    {
        std::vector<MWWorld::Ptr> actors;
        mPhysics->getActorsStandingOn(object, actors);
        return !actors.empty();
    }

    void World::getActorsStandingOn(const MWWorld::ConstPtr& object, std::vector<MWWorld::Ptr>& actors)
    {
        mPhysics->getActorsStandingOn(object, actors);
    }

    bool World::getPlayerCollidingWith(const MWWorld::ConstPtr& object)
    {
        return mPhysics->isObjectCollidingWith(object, MWPhysics::ScriptedCollisionType_Player);
    }

    bool World::getActorCollidingWith(const MWWorld::ConstPtr& object)
    {
        return mPhysics->isObjectCollidingWith(object, MWPhysics::ScriptedCollisionType_Actor);
    }

    void World::hurtStandingActors(const ConstPtr& object, float damage)
    {
        if (MWBase::Environment::get().getWindowManager()->isGuiMode())
            return;

        std::vector<MWWorld::Ptr> actors;
        mPhysics->getActorsStandingOn(object, actors);
        for (const Ptr& actor : actors)
        {
            MWMechanics::CreatureStats& stats = actor.getClass().getCreatureStats(actor);
            if (stats.isDead())
                continue;

            mPhysics->markAsNonSolid(object);

            if (actor == getPlayerPtr() && mGodMode)
                continue;

            MWMechanics::DynamicStat<float> health = stats.getHealth();
            health.setCurrent(health.getCurrent() - damage);
            stats.setHealth(health);

            if (damage > 0.0f)
            {
                if (actor == getPlayerPtr())
                    MWBase::Environment::get().getWindowManager()->activateHitOverlay(false);

                auto healthDamage = ESM::RefId::stringRefId("Health Damage");
                if (!MWBase::Environment::get().getSoundManager()->getSoundPlaying(actor, healthDamage))
                    MWBase::Environment::get().getSoundManager()->playSound3D(actor, healthDamage, 1.0f, 1.0f);
            }
        }
    }

    void World::hurtCollidingActors(const ConstPtr& object, float damage)
    {
        if (MWBase::Environment::get().getWindowManager()->isGuiMode())
            return;

        std::vector<Ptr> actors;
        mPhysics->getActorsCollidingWith(object, actors);
        for (const Ptr& actor : actors)
        {
            MWMechanics::CreatureStats& stats = actor.getClass().getCreatureStats(actor);
            if (stats.isDead())
                continue;

            mPhysics->markAsNonSolid(object);

            if (actor == getPlayerPtr() && mGodMode)
                continue;

            MWMechanics::DynamicStat<float> health = stats.getHealth();
            health.setCurrent(health.getCurrent() - damage);
            stats.setHealth(health);

            if (damage > 0.0f)
            {
                if (actor == getPlayerPtr())
                    MWBase::Environment::get().getWindowManager()->activateHitOverlay(false);

                auto healthDamage = ESM::RefId::stringRefId("Health Damage");
                if (!MWBase::Environment::get().getSoundManager()->getSoundPlaying(actor, healthDamage))
                    MWBase::Environment::get().getSoundManager()->playSound3D(actor, healthDamage, 1.0f, 1.0f);
            }
        }
    }

    float World::getWindSpeed() const
    {
        if (isCellExterior() || isCellQuasiExterior())
            return mWeatherManager->getWindSpeed();
        else
            return 0.f;
    }

    bool World::isInStorm() const
    {
        if (isCellExterior() || isCellQuasiExterior())
            return mWeatherManager->isInStorm();
        else
            return false;
    }

    vsg::vec3 World::getStormDirection() const
    {
        if (isCellExterior() || isCellQuasiExterior())
            return mWeatherManager->getStormDirection();
        else
            return vsg::vec3(0, 1, 0);
    }

    struct GetContainersOwnedByVisitor
    {
        GetContainersOwnedByVisitor(const MWWorld::ConstPtr& owner, std::vector<MWWorld::Ptr>& out)
            : mOwner(owner)
            , mOut(out)
        {
        }

        MWWorld::ConstPtr mOwner;
        std::vector<MWWorld::Ptr>& mOut;

        bool operator()(const MWWorld::Ptr& ptr)
        {
            if (ptr.mRef->isDeleted())
                return true;

            // vanilla Morrowind does not allow to sell items from containers with zero capacity
            if (ptr.getClass().getCapacity(ptr) <= 0.f)
                return true;

            if (ptr.getCellRef().getOwner() == mOwner.getCellRef().getRefId())
                mOut.push_back(ptr);

            return true;
        }
    };

    void World::getContainersOwnedBy(const MWWorld::ConstPtr& owner, std::vector<MWWorld::Ptr>& out)
    {
        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            GetContainersOwnedByVisitor visitor(owner, out);
            cellstore->forEachType<ESM::Container>(visitor);
        }
    }

    void World::getItemsOwnedBy(const MWWorld::ConstPtr& npc, std::vector<MWWorld::Ptr>& out)
    {
        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            cellstore->forEach([&](const auto& ptr) {
                if (ptr.getRefData().isEnabled() && ptr.getCellRef().getOwner() == npc.getCellRef().getRefId())
                    out.push_back(ptr);
                return true;
            });
        }
    }

    bool World::getLOS(const MWWorld::ConstPtr& actor, const MWWorld::ConstPtr& targetActor)
    {
        return mPhysics->getLineOfSight(actor, targetActor);
    }

    float World::getDistToNearestRayHit(const vsg::vec3& from, const vsg::vec3& dir, float maxDist, bool includeWater)
    {
        vsg::vec3 to(dir);
        Misc::VsgMath::normalizeInPlace(to);
        to = from + (to * maxDist);

        int collisionTypes = MWPhysics::Layers::WORLD | MWPhysics::Layers::HEIGHTMAP | MWPhysics::Layers::DOOR;
        if (includeWater)
        {
            collisionTypes |= MWPhysics::Layers::WATER;
        }
        MWPhysics::RayCastingResult result
            = mPhysics->castRay(from, to, { MWWorld::Ptr() }, std::vector<MWWorld::Ptr>(), collisionTypes);

        if (!result.mHit)
            return maxDist;
        else
            return vsg::length(result.mHitPos - from);
    }

    void World::enableActorCollision(const MWWorld::Ptr& actor, bool enable)
    {
        MWPhysics::Actor* physicActor = mPhysics->getActor(actor);
        if (physicActor)
            physicActor->enableCollisionBody(enable);
    }

    static std::optional<ESM::Position> searchMarkerPosition(const CellStore& cellStore, std::string_view editorId)
    {
        for (const MWWorld::LiveCellRef<ESM4::Static>& stat4 : cellStore.getReadOnlyEsm4Statics().mList)
        {
            if (Misc::StringUtils::lowerCase(stat4.mBase->mEditorId) == editorId)
                return stat4.mRef.getPosition();
        }
        return std::nullopt;
    }

    static std::optional<ESM::Position> searchDoorDestInCell(const CellStore& cellStore)
    {
        ESM::RefId cellId = cellStore.getCell()->getId();
        std::vector<const MWWorld::CellRef*> sortedDoors;
        for (const MWWorld::LiveCellRef<ESM::Door>& door : cellStore.getReadOnlyDoors().mList)
        {
            if (!door.mRef.getTeleport())
                continue;
            sortedDoors.push_back(&door.mRef);
        }
        for (const MWWorld::LiveCellRef<ESM4::Door>& door : cellStore.getReadOnlyEsm4Doors().mList)
        {
            if (!door.mRef.getTeleport())
                continue;
            sortedDoors.push_back(&door.mRef);
        }

        // Sort teleporting doors alphabetically, first by ID, then by destination cell to make search consistent
        std::sort(sortedDoors.begin(), sortedDoors.end(), [](const MWWorld::CellRef* lhs, const MWWorld::CellRef* rhs) {
            if (lhs->getRefId() != rhs->getRefId())
                return lhs->getRefId() < rhs->getRefId();

            return lhs->getDestCell() < rhs->getDestCell();
        });

        WorldModel* worldModel = MWBase::Environment::get().getWorldModel();
        for (const MWWorld::CellRef* door : sortedDoors)
        {
            const MWWorld::CellStore& source = worldModel->getCell(door->getDestCell());

            // Find door leading to our current teleport door
            // and use its destination to position inside cell.
            // \note Using _any_ door pointed to the cell,
            // not the one pointed to current door.
            for (const MWWorld::LiveCellRef<ESM::Door>& destDoor : source.getReadOnlyDoors().mList)
            {
                if (cellId == destDoor.mRef.getDestCell())
                {
                    ESM::Position doorDest = destDoor.mRef.getDoorDest();
                    doorDest.rot[0] = doorDest.rot[1] = doorDest.rot[2] = 0;
                    return doorDest;
                }
            }
            for (const MWWorld::LiveCellRef<ESM4::Door>& destDoor : source.getReadOnlyEsm4Doors().mList)
            {
                if (cellId == destDoor.mRef.getDestCell())
                    return destDoor.mRef.getDoorDest();
            }
        }

        return std::nullopt;
    }

    ESM::RefId World::findInteriorPosition(std::string_view name, ESM::Position& pos)
    {
        pos.rot[0] = pos.rot[1] = pos.rot[2] = 0;
        pos.pos[0] = pos.pos[1] = pos.pos[2] = 0;

        const MWWorld::CellStore* cellStore = mWorldModel.findInterior(name);
        if (!cellStore)
            return ESM::RefId();
        ESM::RefId cellId = cellStore->getCell()->getId();

        if (std::optional<ESM::Position> destPos = searchMarkerPosition(*cellStore, "cocmarkerheading"))
        {
            pos = *destPos;
            return cellId;
        }
        if (std::optional<ESM::Position> destPos = searchDoorDestInCell(*cellStore))
        {
            pos = *destPos;
            return cellId;
        }
        if (std::optional<ESM::Position> destPos = searchMarkerPosition(*cellStore, "xmarkerheading"))
        {
            pos = *destPos;
            return cellId;
        }

        // Fall back to the first static location.
        const MWWorld::CellRefList<ESM4::Static>::List& statics4 = cellStore->getReadOnlyEsm4Statics().mList;
        if (!statics4.empty())
        {
            pos = statics4.begin()->mRef.getPosition();
            pos.rot[0] = pos.rot[1] = pos.rot[2] = 0;
            return cellId;
        }

        const MWWorld::CellRefList<ESM::Static>::List& statics = cellStore->getReadOnlyStatics().mList;
        if (!statics.empty())
        {
            pos = statics.begin()->mRef.getPosition();
            pos.rot[0] = pos.rot[1] = pos.rot[2] = 0;
            return cellId;
        }

        return ESM::RefId();
    }

    ESM::RefId World::findExteriorPosition(std::string_view nameId, ESM::Position& pos)
    {
        pos.rot[0] = pos.rot[1] = pos.rot[2] = 0;

        const MWWorld::CellStore* cellStore = mWorldModel.findCell(nameId);

        if (cellStore != nullptr && !cellStore->isExterior())
            return ESM::RefId();

        if (!cellStore)
        {
            size_t comma = nameId.find(',');
            if (comma != std::string::npos)
            {
                int x, y;
                std::from_chars_result xResult = std::from_chars(nameId.data(), nameId.data() + comma, x);
                std::from_chars_result yResult
                    = std::from_chars(nameId.data() + comma + 1, nameId.data() + nameId.size(), y);
                if (xResult.ec == std::errc::result_out_of_range || yResult.ec == std::errc::result_out_of_range)
                    throw std::runtime_error("Cell coordinates out of range.");
                else if (xResult.ec == std::errc{} && yResult.ec == std::errc{})
                    cellStore
                        = &mWorldModel.getExterior(ESM::ExteriorCellLocation(x, y, ESM::Cell::sDefaultWorldspaceId));
                // ignore std::errc::invalid_argument, as this means that name probably refers to a interior cell
                // instead of comma separated coordinates
            }
        }

        if (!cellStore)
            return ESM::RefId();
        const MWWorld::Cell* ext = cellStore->getCell();

        if (std::optional<ESM::Position> destPos = searchMarkerPosition(*cellStore, "cocmarkerheading"))
        {
            pos = *destPos;
            return ext->getId();
        }
        if (std::optional<ESM::Position> destPos = searchMarkerPosition(*cellStore, "xmarkerheading"))
        {
            pos = *destPos;
            return ext->getId();
        }

        int x = ext->getGridX();
        int y = ext->getGridY();
        const vsg::vec2 posFromIndex = indexToPosition(ESM::ExteriorCellLocation(x, y, ext->getWorldSpace()), true);
        pos.pos[0] = posFromIndex.x;
        pos.pos[1] = posFromIndex.y;

        // Note: Z pos will be adjusted by adjustPosition later
        pos.pos[2] = 0;

        return ext->getId();
    }

    void World::enableTeleporting(bool enable)
    {
        mTeleportEnabled = enable;
    }

    bool World::isTeleportingEnabled() const
    {
        return mTeleportEnabled;
    }

    void World::enableLevitation(bool enable)
    {
        mLevitationEnabled = enable;
    }

    bool World::isLevitationEnabled() const
    {
        return mLevitationEnabled;
    }

    void World::reattachPlayerCamera()
    {
        mRendering->rebuildPtr(getPlayerPtr());
    }

    bool World::getGodModeState() const
    {
        return mGodMode;
    }

    bool World::toggleGodMode()
    {
        mGodMode = !mGodMode;

        return mGodMode;
    }

    bool World::toggleScripts()
    {
        mScriptsEnabled = !mScriptsEnabled;
        return mScriptsEnabled;
    }

    bool World::getScriptsEnabled() const
    {
        return mScriptsEnabled;
    }

    void World::loadContentFiles(const Files::Collections& fileCollections, const std::vector<std::string>& content,
        ToUTF8::Utf8Encoder* encoder, MWState::Loading& state)
    {
        GameContentLoader gameContentLoader;
        EsmLoader esmLoader(mStore, mReaders, encoder, mESMVersions);

        gameContentLoader.addLoader(".esm", esmLoader);
        gameContentLoader.addLoader(".esp", esmLoader);
        gameContentLoader.addLoader(".omwgame", esmLoader);
        gameContentLoader.addLoader(".omwaddon", esmLoader);
        gameContentLoader.addLoader(".project", esmLoader);

        OMWScriptsLoader omwScriptsLoader(mStore);
        gameContentLoader.addLoader(".omwscripts", omwScriptsLoader);

        int idx = 0;
        for (const std::string& file : content)
        {
            const Files::MultiDirCollection& col = fileCollections.getCollection(Misc::getFileExtension(file));
            if (col.doesExist(file))
            {
                gameContentLoader.load(col.getPath(file), idx, state);
            }
            else
            {
                std::string message = "Failed loading " + file + ": the content file does not exist";
                throw std::runtime_error(message);
            }
            idx++;
        }

        if (const auto v = esmLoader.getMasterFileFormat(); v.has_value() && *v == 0)
            ensureNeededRecords(); // Insert records that may not be present in all versions of master files.
    }

    void World::loadGroundcoverFiles(const Files::Collections& fileCollections,
        const std::vector<std::string>& groundcoverFiles, ToUTF8::Utf8Encoder* encoder, Loading::Listener* listener)
    {
        if (!Settings::groundcover().mEnabled)
            return;

        Log(Debug::Info) << "Loading groundcover:";

        mGroundcoverStore.init(mStore.get<ESM::Static>(), fileCollections, groundcoverFiles, encoder, listener);
    }

    MWWorld::SpellCastState World::startSpellCast(const Ptr& actor)
    {
        MWMechanics::CreatureStats& stats = actor.getClass().getCreatureStats(actor);

        std::string_view message;
        MWWorld::SpellCastState result = MWWorld::SpellCastState::Success;
        bool isPlayer = (actor == getPlayerPtr());

        const ESM::RefId& selectedSpell = stats.getSpells().getSelectedSpell();

        if (!selectedSpell.empty())
        {
            const ESM::Spell* spell = mStore.get<ESM::Spell>().find(selectedSpell);
            int spellCost = MWMechanics::calcSpellCost(*spell);
            const float spellCostF = static_cast<float>(spellCost);

            // Check mana
            bool godmode = (isPlayer && mGodMode);
            MWMechanics::DynamicStat<float> magicka = stats.getMagicka();
            if (spellCost > 0 && magicka.getCurrent() < spellCostF && !godmode)
            {
                message = "#{sMagicInsufficientSP}";
                result = MWWorld::SpellCastState::InsufficientMagicka;
            }

            // If this is a power, check if it was already used in the last 24h
            if (result == MWWorld::SpellCastState::Success && spell->mData.mType == ESM::Spell::ST_Power
                && !stats.getSpells().canUsePower(spell))
            {
                message = "#{sPowerAlreadyUsed}";
                result = MWWorld::SpellCastState::PowerAlreadyUsed;
            }

            if (result == MWWorld::SpellCastState::Success && !godmode)
            {
                // Reduce mana
                magicka.setCurrent(magicka.getCurrent() - spellCostF);
                stats.setMagicka(magicka);

                // Reduce fatigue (note that in the vanilla game, both GMSTs are 0, and there's no fatigue loss)
                static const float fFatigueSpellBase
                    = mStore.get<ESM::GameSetting>().find("fFatigueSpellBase")->mValue.getFloat();
                static const float fFatigueSpellMult
                    = mStore.get<ESM::GameSetting>().find("fFatigueSpellMult")->mValue.getFloat();
                MWMechanics::DynamicStat<float> fatigue = stats.getFatigue();
                const float normalizedEncumbrance = actor.getClass().getNormalizedEncumbrance(actor);

                float fatigueLoss = spellCostF * (fFatigueSpellBase + normalizedEncumbrance * fFatigueSpellMult);
                fatigue.setCurrent(fatigue.getCurrent() - fatigueLoss);
                stats.setFatigue(fatigue);
            }
        }

        if (isPlayer && result != MWWorld::SpellCastState::Success)
            MWBase::Environment::get().getWindowManager()->messageBox(message);

        return result;
    }

    void World::castSpell(const Ptr& actor, bool scriptedSpell)
    {
        MWMechanics::CreatureStats& stats = actor.getClass().getCreatureStats(actor);

        const bool casterIsPlayer = actor == MWMechanics::getPlayer();
        MWWorld::Ptr target;
        // For scripted spells we should not use hit contact
        if (scriptedSpell)
        {
            if (!casterIsPlayer)
            {
                for (const auto& package : stats.getAiSequence())
                {
                    if (package->getTypeId() == MWMechanics::AiPackageTypeId::Cast)
                    {
                        target = package->getTarget();
                        break;
                    }
                }
            }
        }
        else
        {
            if (casterIsPlayer)
                target = getFocusObject();

            if (target.isEmpty() || !target.getClass().hasToolTip(target))
            {
                // For actor targets, we want to use melee hit contact.
                // This is to give a slight tolerance for errors, especially with creatures like the Skeleton that would
                // be very hard to aim at otherwise.
                // For object targets, we want the detailed shapes (rendering raycast).
                // If we used the bounding boxes for static objects, then we would not be able to target e.g.
                // objects lying on a shelf.
                const float fCombatDistance = mStore.get<ESM::GameSetting>().find("fCombatDistance")->mValue.getFloat();
                target = MWMechanics::getHitContact(actor, fCombatDistance).first;

                if (target.isEmpty())
                {
                    const vsg::vec3 origin = getActorHeadPosition(actor);
                    const vsg::dquat orient = Misc::VsgMath::makeRotateFromAxis(
                                                  actor.getRefData().getPosition().rot[0], vsg::vec3(-1, 0, 0))
                        * Misc::VsgMath::makeRotateFromAxis(
                            actor.getRefData().getPosition().rot[2], vsg::vec3(0, 0, -1));
                    const vsg::vec3 direction = vsg::quat(orient) * vsg::vec3(0, 1, 0);
                    const vsg::vec3 dest = origin + direction * getMaxActivationDistance();
                    const auto result = mRendering->castRay(origin, dest, true, true);
                    if (result.mHit)
                        target = result.mHitObject;
                }
            }
        }

        vsg::vec3 hitPosition = actor.getRefData().getPosition().asVec3();
        if (!target.isEmpty())
        {
            // Touch explosion placement doesn't depend on where the target was "touched".
            // In Morrowind, it's at 0.7 of the actor's AABB height for actors
            // or at 0.7 of the player's height for non-actors if the player is the caster
            // This is probably meant to prevent the explosion from being too far above on large objects
            // but it often puts the explosions way above small objects, so we'll deviate here
            // and use the object's bounds when reasonable (it's $CURRENT_YEAR, we can afford that)
            // Note collision object origin is intentionally not used
            hitPosition = target.getRefData().getPosition().asVec3();
            constexpr float explosionHeight = 0.7f;
            float targetHeight = getHalfExtents(target).z * 2.f;
            if (!target.getClass().isActor() && casterIsPlayer)
            {
                const float playerHeight = getHalfExtents(actor).z * 2.f;
                targetHeight = std::min(targetHeight, playerHeight);
            }
            hitPosition.z += targetHeight * explosionHeight;
        }

        const ESM::RefId& selectedSpell = stats.getSpells().getSelectedSpell();

        MWMechanics::CastSpell cast(actor, target, false, scriptedSpell);
        cast.mHitPosition = hitPosition;

        if (!selectedSpell.empty())
        {
            const ESM::Spell* spell = mStore.get<ESM::Spell>().find(selectedSpell);
            cast.cast(spell);
        }
        else
        {
            MWWorld::ContainerStore& inv = actor.getClass().getContainerStore(actor);
            if (inv.getSelectedEnchantItem() != inv.end())
            {
                const auto& itemPtr = *inv.getSelectedEnchantItem();
                cast.cast(itemPtr);
            }
        }
    }

    void World::launchProjectile(MWWorld::Ptr& actor, MWWorld::Ptr& projectile, const vsg::vec3& worldPos,
        const vsg::dquat& orient, MWWorld::Ptr& bow, float speed, float attackStrength)
    {
        // An initial position of projectile can be outside shooter's collision box, so any object between shooter and
        // launch position will be ignored. To avoid this issue, we should check for impact immediately before launch
        // the projectile. So we cast a 1-yard-length ray from shooter to launch position and check if there are
        // collisions in this area.
        // TODO: as a better solutuon we should handle projectiles during physics update, not during world update.
        const vsg::vec3 sourcePos = worldPos + vsg::quat(orient) * vsg::vec3(0, -1, 0) * 64.f;

        // For AI actors, get combat targets to use in the ray cast. Only those targets will return a positive hit
        // result.
        std::vector<MWWorld::Ptr> targetActors;
        if (!actor.isEmpty() && actor.getClass().isActor() && actor != MWMechanics::getPlayer())
            actor.getClass().getCreatureStats(actor).getAiSequence().getCombatTargets(targetActors);

        // Check for impact, if yes, handle hit
        MWPhysics::RayCastingResult result
            = mPhysics->castRay(sourcePos, worldPos, { actor }, targetActors, 0xff, MWPhysics::Layers::PROJECTILE);

        if (result.mHit)
        {
            MWMechanics::projectileHit(actor, result.mHitObject, bow, projectile, result.mHitPos, attackStrength);
            return;
        }

        // Bail out if the launch position is underwater
        if (isUnderwater(MWMechanics::getPlayer().getCell(), worldPos))
        {
            MWMechanics::projectileHit(actor, Ptr(), bow, projectile, worldPos, attackStrength);
            mRendering->emitWaterRipple(worldPos);
            return;
        }

        mProjectileManager->launchProjectile(actor, projectile, worldPos, orient, bow, speed, attackStrength);
    }

    void World::launchMagicBolt(
        const ESM::RefId& spellId, const MWWorld::Ptr& caster, const vsg::vec3& fallbackDirection, ESM::RefNum item)
    {
        mProjectileManager->launchMagicBolt(spellId, caster, fallbackDirection, item);
    }

    void World::updateProjectilesCasters()
    {
        mProjectileManager->updateCasters();
    }

    void World::applyLoopingParticles(const MWWorld::Ptr& ptr) const
    {
        const MWWorld::Class& cls = ptr.getClass();
        if (cls.isActor())
        {
            std::set<ESM::RefId> playing;
            for (const auto& params : cls.getCreatureStats(ptr).getActiveSpells())
            {
                for (const auto& effect : params.getEffects())
                {
                    if (playing.insert(effect.mEffectId).second)
                    {
                        const auto magicEffect = mStore.get<ESM::MagicEffect>().find(effect.mEffectId);
                        if (magicEffect->mData.mFlags & ESM::MagicEffect::ContinuousVfx)
                            MWMechanics::playEffects(ptr, *magicEffect, false);
                    }
                }
            }
        }
    }

    const std::vector<std::string>& World::getContentFiles() const
    {
        return mContentFiles;
    }

    void World::breakInvisibility(const Ptr& actor)
    {
        actor.getClass().getCreatureStats(actor).getActiveSpells().purgeEffect(actor, ESM::MagicEffect::Invisibility);

        // Normally updated once per frame, but here it is kinda important to do it right away.
        MWBase::Environment::get().getMechanicsManager()->updateMagicEffects(actor);
    }

    bool World::useTorches() const
    {
        // If we are in exterior, check the weather manager.
        // In interiors there are no precipitations and sun, so check the ambient
        // Looks like pseudo-exteriors considered as interiors in this case
        MWWorld::CellStore* cell = mPlayer->getPlayer().getCell();
        if (cell->isExterior())
        {
            float hour = getTimeStamp().getHour();
            return mWeatherManager->useTorches(hour);
        }
        else
        {
            const MWWorld::Cell& cellVariant = *cell->getCell();
            uint32_t ambient = cellVariant.getMood().mAmbiantColor;
            int ambientTotal = (ambient & 0xff) + ((ambient >> 8) & 0xff) + ((ambient >> 16) & 0xff);
            return !cell->getCell()->noSleep() && ambientTotal <= 201;
        }
    }

    vsg::vec4 World::getSunLightPosition() const
    {
        return mRendering->getSunLightPosition();
    }

    float World::getSunVisibility() const
    {
        return mWeatherManager->getSunVisibility();
    }

    float World::getSunPercentage() const
    {
        return mWeatherManager->getSunPercentage(getTimeStamp().getHour());
    }

    float World::getPhysicsFrameRateDt() const
    {
        return mPhysics->getPhysicsDt();
    }

    bool World::findInteriorPositionInWorldSpace(const MWWorld::CellStore* cell, vsg::vec3& result)
    {
        if (cell->isExterior())
            return false;

        // Search for a 'nearest' exterior, counting each cell between the starting
        // cell and the exterior as a distance of 1.  Will fail for isolated interiors.
        std::set<ESM::RefId> checkedCells;
        std::set<ESM::RefId> currentCells;
        std::set<ESM::RefId> nextCells;
        nextCells.insert(cell->getCell()->getId());

        while (!nextCells.empty())
        {
            currentCells = nextCells;
            nextCells.clear();
            for (const auto& currentCell : currentCells)
            {
                MWWorld::CellStore& next = mWorldModel.getCell(currentCell);

                // Check if any door in the cell leads to an exterior directly
                for (const MWWorld::LiveCellRef<ESM::Door>& ref : next.getReadOnlyDoors().mList)
                {
                    if (!ref.mRef.getTeleport())
                        continue;

                    if (ref.mRef.getDestCell().is<ESM::ESM3ExteriorCellRefId>())
                    {
                        ESM::Position pos = ref.mRef.getDoorDest();
                        result = pos.asVec3();
                        return true;
                    }
                    else
                    {
                        ESM::RefId dest = ref.mRef.getDestCell();
                        if (!checkedCells.count(dest) && !currentCells.count(dest))
                            nextCells.insert(dest);
                    }
                }

                checkedCells.insert(currentCell);
            }
        }

        // No luck :(
        return false;
    }

    MWWorld::ConstPtr World::getClosestMarker(const MWWorld::ConstPtr& ptr, const ESM::RefId& id)
    {
        if (ptr.getCell()->isExterior())
        {
            return getClosestMarkerFromExteriorPosition(mPlayer->getLastKnownExteriorPosition(), id);
        }

        // Search for a 'nearest' marker, counting each cell between the starting
        // cell and the exterior as a distance of 1.  If an exterior is found, jump
        // to the nearest exterior marker, without further interior searching.
        std::set<ESM::RefId> checkedCells;
        std::set<ESM::RefId> currentCells;
        std::set<ESM::RefId> nextCells;
        MWWorld::ConstPtr closestMarker;

        nextCells.insert(ptr.getCell()->getCell()->getId());
        while (!nextCells.empty())
        {
            currentCells.clear();
            std::swap(currentCells, nextCells);
            for (const auto& cell : currentCells)
            {
                MWWorld::CellStore& next = mWorldModel.getCell(cell);
                checkedCells.insert(cell);

                closestMarker = next.searchConst(id);
                if (!closestMarker.isEmpty())
                {
                    return closestMarker;
                }

                // Check if any door in the cell leads to an exterior directly
                for (const MWWorld::LiveCellRef<ESM::Door>& ref : next.getReadOnlyDoors().mList)
                {
                    if (!ref.mRef.getTeleport())
                        continue;

                    if (ref.mRef.getDestCell().is<ESM::ESM3ExteriorCellRefId>())
                    {
                        vsg::vec3 worldPos = ref.mRef.getDoorDest().asVec3();
                        return getClosestMarkerFromExteriorPosition(worldPos, id);
                    }
                    else
                    {
                        const auto& dest = ref.mRef.getDestCell();
                        if (!checkedCells.contains(dest) && !currentCells.contains(dest))
                            nextCells.insert(dest);
                    }
                }
            }
        }
        return MWWorld::Ptr();
    }

    MWWorld::ConstPtr World::getClosestMarkerFromExteriorPosition(const vsg::vec3& worldPos, const ESM::RefId& id)
    {
        const ESM::ExteriorCellLocation posIndex = ESM::positionToExteriorCellLocation(worldPos.x, worldPos.y);

        // Potential optimization: don't scan the entire world for markers and actually do the Todd spiral
        std::vector<Ptr> markers;
        mWorldModel.getExteriorPtrs(id, markers);

        struct MarkerInfo
        {
            Ptr mPtr;
            int mColumn, mRow; // Local coordinates in the valid marker grid
        };
        std::vector<MarkerInfo> validMarkers;
        validMarkers.reserve(markers.size());

        // The idea is to collect all markers that belong to the smallest possible square grid around worldPos
        // They are grouped with their position on that grid's edge where the origin is the SW corner
        int minGridSize = std::numeric_limits<int>::max();
        for (const Ptr& marker : markers)
        {
            const vsg::vec3 markerPos = marker.getRefData().getPosition().asVec3();
            const ESM::ExteriorCellLocation index = ESM::positionToExteriorCellLocation(markerPos.x, markerPos.y);

            const int deltaX = index.mX - posIndex.mX;
            const int deltaY = index.mY - posIndex.mY;
            const int gridSize = std::max(std::abs(deltaX), std::abs(deltaY)) * 2;
            if (gridSize == 0)
                return marker;

            if (gridSize <= minGridSize)
            {
                if (gridSize < minGridSize)
                {
                    validMarkers.clear();
                    minGridSize = gridSize;
                }
                validMarkers.push_back({ marker, gridSize / 2 + deltaX, gridSize / 2 + deltaY });
            }
        }

        ConstPtr closestMarker;
        if (validMarkers.empty())
            return closestMarker;
        if (validMarkers.size() == 1)
            return validMarkers[0].mPtr;

        // All the markers are on the edge of the grid
        // Break ties by picking the earliest marker on SW -> SE -> NE -> NW -> SW path
        int earliestDistance = std::numeric_limits<int>::max();
        for (const MarkerInfo& marker : validMarkers)
        {
            int distance = 0;
            if (marker.mRow == 0) // South edge (plus SW and SE corners)
                distance = marker.mColumn;
            else if (marker.mColumn == minGridSize) // East edge and NE corner
                distance = minGridSize + marker.mRow;
            else if (marker.mRow == minGridSize) // North edge and NW corner
                distance = minGridSize * 3 - marker.mColumn;
            else // West edge
                distance = minGridSize * 4 - marker.mRow;
            if (distance < earliestDistance)
            {
                closestMarker = marker.mPtr;
                earliestDistance = distance;
            }
        }
        return closestMarker;
    }

    void World::rest(double hours)
    {
        mWorldModel.forEachLoadedCellStore([hours](CellStore& store) { store.rest(hours); });
    }

    void World::rechargeItems(float duration, bool activeOnly)
    {
        MWWorld::Ptr player = getPlayerPtr();
        player.getClass().getInventoryStore(player).rechargeItems(duration);

        if (activeOnly)
        {
            for (auto& cell : mWorldScene->getActiveCells())
            {
                cell->recharge(duration);
            }
        }
        else
            mWorldModel.forEachLoadedCellStore([duration](CellStore& store) { store.recharge(duration); });
    }

    void World::teleportToClosestMarker(const MWWorld::Ptr& ptr, const ESM::RefId& id)
    {
        MWWorld::ConstPtr closestMarker = getClosestMarker(ptr, id);

        if (closestMarker.isEmpty())
        {
            Log(Debug::Warning) << "Failed to teleport: no closest marker found";
            return;
        }

        ESM::RefId cellId = closestMarker.mCell->getCell()->getId();

        MWWorld::ActionTeleport action(cellId, closestMarker.getRefData().getPosition(), false);
        action.execute(ptr);
    }

    std::unique_ptr<MWWorld::WeatherManager> World::makeWeatherManager()
    {
        // OpenEden (task 0127): a game pack's weather with [Game] neutral world and [Game] neutral weather; else
        // Morrowind's, as always. The setup's tables are copied into the manager; its provider is shared.
        const std::unique_ptr<NeutralWeatherSetup> neutral = makeSessionNeutralWeather();
        return std::make_unique<MWWorld::WeatherManager>(*mRendering, mStore, neutral.get());
    }

    void World::updateWeather(float duration, bool paused)
    {
        bool isExterior = isCellExterior() || isCellQuasiExterior();
        if (mPlayer->wasTeleported())
        {
            mPlayer->setTeleported(false);

            const ESM::RefId playerRegion = mWeatherManager->regionOf(*getPlayerPtr().getCell());
            mWeatherManager->playerTeleported(playerRegion, isExterior);
        }

        const TimeStamp time = getTimeStamp();
        mWeatherManager->update(duration, paused, time, isExterior);
    }

    struct AddDetectedReferenceVisitor
    {
        std::vector<Ptr>& mOut;
        Ptr mDetector;
        float mSquaredDist;
        World::DetectionType mType;
        const MWWorld::ESMStore& mStore;

        bool operator()(const MWWorld::Ptr& ptr)
        {
            if (vsg::length2(vsg::vec3(ptr.getRefData().getPosition().asVec3())
                    - vsg::vec3(mDetector.getRefData().getPosition().asVec3()))
                >= mSquaredDist)
                return true;

            if (!ptr.getRefData().isEnabled() || ptr.mRef->isDeleted())
                return true;

            // Consider references inside containers as well (except if we are looking for a Creature, they cannot be in
            // containers)
            bool isContainer = ptr.getClass().getType() == ESM::Container::sRecordId;
            if (mType != World::Detect_Creature && (ptr.getClass().isActor() || isContainer))
            {
                // but ignore containers without resolved content
                if (isContainer && ptr.getRefData().getCustomData() == nullptr)
                {
                    for (const auto& containerItem : ptr.get<ESM::Container>()->mBase->mInventory.mList)
                    {
                        if (containerItem.mCount)
                        {
                            try
                            {
                                ManualRef ref(mStore, containerItem.mItem, containerItem.mCount);
                                if (needToAdd(ref.getPtr(), mDetector))
                                {
                                    mOut.push_back(ptr);
                                    return true;
                                }
                            }
                            catch (const std::exception& e)
                            {
                                Log(Debug::Warning)
                                    << "Failed to process container item " << containerItem.mItem << ": " << e.what();
                            }
                        }
                    }
                    return true;
                }

                MWWorld::ContainerStore& store = ptr.getClass().getContainerStore(ptr);
                {
                    for (MWWorld::ContainerStoreIterator it = store.begin(); it != store.end(); ++it)
                    {
                        if (needToAdd(*it, mDetector))
                        {
                            mOut.push_back(ptr);
                            return true;
                        }
                    }
                }
            }

            if (needToAdd(ptr, mDetector))
                mOut.push_back(ptr);

            return true;
        }

        bool needToAdd(const MWWorld::Ptr& ptr, const MWWorld::Ptr& detector)
        {
            if (mType == World::Detect_Creature)
            {
                // If in werewolf form, this detects only NPCs, otherwise only creatures
                if (detector.getClass().isNpc() && detector.getClass().getNpcStats(detector).isWerewolf())
                {
                    if (ptr.getClass().getType() != ESM::NPC::sRecordId)
                        return false;
                }
                else if (ptr.getClass().getType() != ESM::Creature::sRecordId)
                    return false;

                if (ptr.getClass().getCreatureStats(ptr).isDead())
                    return false;
            }
            if (mType == World::Detect_Key && !ptr.getClass().isKey(ptr))
                return false;
            if (mType == World::Detect_Enchantment && ptr.getClass().getEnchantment(ptr).empty())
                return false;
            return true;
        }
    };

    void World::listDetectedReferences(const Ptr& ptr, std::vector<Ptr>& out, DetectionType type)
    {
        const MWMechanics::MagicEffects& effects = ptr.getClass().getCreatureStats(ptr).getMagicEffects();
        float dist = 0;
        if (type == World::Detect_Creature)
            dist = effects.getOrDefault(ESM::MagicEffect::DetectAnimal).getMagnitude();
        else if (type == World::Detect_Key)
            dist = effects.getOrDefault(ESM::MagicEffect::DetectKey).getMagnitude();
        else if (type == World::Detect_Enchantment)
            dist = effects.getOrDefault(ESM::MagicEffect::DetectEnchantment).getMagnitude();

        if (dist <= 0.0f)
            return;

        dist = feetToGameUnits(dist);

        AddDetectedReferenceVisitor visitor{ out, ptr, dist * dist, type, mStore };

        for (CellStore* cellStore : mWorldScene->getActiveCells())
        {
            cellStore->forEach(visitor);
        }
    }

    float World::feetToGameUnits(float feet)
    {
        // Original engine rounds size upward
        static const float unitsPerFoot = std::ceil(Constants::UnitsPerFoot);
        return feet * unitsPerFoot;
    }

    MWWorld::Ptr World::getPlayerPtr()
    {
        return mPlayer->getPlayer();
    }

    MWWorld::ConstPtr World::getPlayerConstPtr() const
    {
        return mPlayer->getConstPlayer();
    }

    void World::updateDialogueGlobals()
    {
        MWWorld::Ptr player = getPlayerPtr();
        int bounty = player.getClass().getNpcStats(player).getBounty();
        int playerGold = player.getClass().getContainerStore(player).count(ContainerStore::sGoldId);

        static float fCrimeGoldDiscountMult
            = mStore.get<ESM::GameSetting>().find("fCrimeGoldDiscountMult")->mValue.getFloat();
        static float fCrimeGoldTurnInMult
            = mStore.get<ESM::GameSetting>().find("fCrimeGoldTurnInMult")->mValue.getFloat();

        const float bountyF = static_cast<float>(bounty);
        int discount = static_cast<int>(bountyF * fCrimeGoldDiscountMult);
        int turnIn = static_cast<int>(bountyF * fCrimeGoldTurnInMult);

        if (bounty > 0)
        {
            discount = std::max(1, discount);
            turnIn = std::max(1, turnIn);
        }

        mGlobalVariables[Globals::sPCHasCrimeGold].setInteger((bounty <= playerGold) ? 1 : 0);

        mGlobalVariables[Globals::sPCHasGoldDiscount].setInteger((discount <= playerGold) ? 1 : 0);
        mGlobalVariables[Globals::sCrimeGoldDiscount].setInteger(discount);

        mGlobalVariables[Globals::sCrimeGoldTurnIn].setInteger(turnIn);
        mGlobalVariables[Globals::sPCHasTurnIn].setInteger((turnIn <= playerGold) ? 1 : 0);
    }

    void World::confiscateStolenItems(const Ptr& ptr)
    {
        MWWorld::ConstPtr prisonMarker = getClosestMarker(ptr, ESM::RefId::stringRefId("prisonmarker"));
        if (prisonMarker.isEmpty())
        {
            Log(Debug::Warning) << "Failed to confiscate items: no closest prison marker found.";
            return;
        }
        ESM::RefId prisonName = prisonMarker.getCellRef().getDestCell();
        if (prisonName.empty())
        {
            Log(Debug::Warning) << "Failed to confiscate items: prison marker not linked to prison interior";
            return;
        }
        MWWorld::CellStore& prison = mWorldModel.getCell(prisonName);

        MWWorld::Ptr closestChest = prison.search(ESM::RefId::stringRefId("stolen_goods"));
        if (!closestChest.isEmpty()) // Found a close chest
        {
            MWBase::Environment::get().getMechanicsManager()->confiscateStolenItems(ptr, closestChest);
        }
        else
            Log(Debug::Warning) << "Failed to confiscate items: no stolen_goods container found";
    }

    void World::goToJail()
    {
        const MWWorld::Ptr player = getPlayerPtr();
        if (!mGoToJail)
        {
            // Reset bounty and forget the crime now, but don't change cell yet (the player should be able to read the
            // dialog text first)
            mGoToJail = true;
            mPlayerInJail = true;

            int bounty = player.getClass().getNpcStats(player).getBounty();
            player.getClass().getNpcStats(player).setBounty(0);
            mPlayer->recordCrimeId();
            confiscateStolenItems(player);

            static int iDaysinPrisonMod = mStore.get<ESM::GameSetting>().find("iDaysinPrisonMod")->mValue.getInteger();
            mDaysInPrison = std::max(1, bounty / iDaysinPrisonMod);

            return;
        }
        else
        {
            if (MWBase::Environment::get().getMechanicsManager()->isAttackPreparing(player))
            {
                player.getClass().getCreatureStats(player).setAttackingOrSpell(false);
            }

            mPlayer->setDrawState(MWMechanics::DrawState::Nothing);
            mGoToJail = false;

            MWBase::Environment::get().getWindowManager()->removeGuiMode(MWGui::GM_Dialogue);

            MWBase::Environment::get().getWindowManager()->goToJail(mDaysInPrison);
        }
    }

    bool World::isPlayerInJail() const
    {
        return mPlayerInJail;
    }

    void World::setPlayerTraveling(bool traveling)
    {
        mPlayerTraveling = traveling;
    }

    bool World::isPlayerTraveling() const
    {
        return mPlayerTraveling;
    }

    float World::getTerrainHeightAt(const vsg::vec3& worldPos, ESM::RefId worldspace) const
    {
        return mRendering->getTerrainHeightAt(worldPos, worldspace);
    }

    vsg::vec3 World::getHalfExtents(const ConstPtr& object, bool rendering) const
    {
        if (!object.getClass().isActor())
            return mRendering->getHalfExtents(object);

        // Handle actors separately because of bodyparts
        if (rendering)
            return mPhysics->getRenderingHalfExtents(object);
        else
            return mPhysics->getHalfExtents(object);
    }

    std::filesystem::path World::exportSceneGraph(const Ptr& ptr)
    {
        /*
        if (!ptr.isEmpty())
        {
            mRendering->pagingBlacklistObject(mStore.find(ptr.getCellRef().getRefId()), ptr);
            mWorldScene->removeFromPagedRefs(ptr);
        }
        */
        mRendering->exportSceneGraph(ptr, mUserDataPath);
        return mUserDataPath;
    }

    void World::spawnRandomCreature(const ESM::RefId& creatureList)
    {
        const ESM::CreatureLevList* list = mStore.get<ESM::CreatureLevList>().find(creatureList);

        static int iNumberCreatures = mStore.get<ESM::GameSetting>().find("iNumberCreatures")->mValue.getInteger();
        int numCreatures = 1 + Misc::Rng::rollDice(iNumberCreatures, mPrng); // [1, iNumberCreatures]

        for (int i = 0; i < numCreatures; ++i)
        {
            const ESM::RefId& selectedCreature = MWMechanics::getLevelledItem(list, true, mPrng);
            if (selectedCreature.empty())
                continue;

            MWWorld::ManualRef ref(mStore, selectedCreature, 1);

            safePlaceObject(ref.getPtr(), getPlayerPtr(), getPlayerPtr().getCell(), 0, 220.f);
        }
    }

    void World::spawnEffect(VFS::Path::NormalizedView model, const std::string& textureOverride,
        const vsg::vec3& worldPos, float scale, bool isMagicVFX, [[maybe_unused]] bool useAmbientLight,
        std::string_view effectId, bool loop)
    {
        // openeden-vsg: useAmbientLight is not applied yet; vsgopenmw lights effects as its materials say.
        mRendering->spawnEffect(
            std::string(model.value()), textureOverride, worldPos, scale, isMagicVFX, effectId, loop);
    }

    void World::removeEffect(std::string_view effectId)
    {
        mRendering->removeEffect(effectId);
    }

    struct ResetActorsVisitor
    {
        World& mWorld;

        bool operator()(const Ptr& ptr)
        {
            if (ptr.getClass().isActor() && ptr.getCellRef().hasContentFile())
            {
                if (ptr.getCell()->movedHere(ptr))
                    return true;

                const ESM::Position& origPos = ptr.getCellRef().getPosition();
                mWorld.moveObject(ptr, origPos.asVec3());
                mWorld.rotateObject(ptr, origPos.asRotationVec3());
                ptr.getClass().adjustPosition(ptr, true);
            }
            return true;
        }
    };

    void World::resetActors()
    {
        for (CellStore* cellstore : mWorldScene->getActiveCells())
        {
            ResetActorsVisitor visitor{ *this };
            cellstore->forEach(visitor);
        }
    }

    bool World::isWalkingOnWater(const ConstPtr& actor) const
    {
        const MWPhysics::Actor* physicActor = mPhysics->getActor(actor);
        if (physicActor && physicActor->isWalkingOnWater())
            return true;
        return false;
    }

    vsg::vec3 World::aimToTarget(const ConstPtr& actor, const ConstPtr& target, bool isRangedCombat)
    {
        vsg::vec3 weaponPos = actor.getRefData().getPosition().asVec3();
        float heightRatio = isRangedCombat ? 2.f * Constants::TorsoHeight : 1.f;
        weaponPos.z += mPhysics->getHalfExtents(actor).z * heightRatio;
        vsg::vec3 targetPos = mPhysics->getCollisionObjectPosition(target);
        return (targetPos - weaponPos);
    }

    namespace
    {
        void preload(MWWorld::Scene* scene, const ESMStore& store, const ESM::RefId& obj)
        {
            if (obj.empty())
                return;
            try
            {
                MWWorld::ManualRef ref(store, obj);
                std::string model = ref.getPtr().getClass().getCorrectedModel(ref.getPtr());
                if (!model.empty())
                    scene->preload(model, ref.getPtr().getClass().useAnim());
            }
            catch (const std::exception& e)
            {
                Log(Debug::Warning) << "Failed to preload scene object " << obj << ": " << e.what();
            }
        }
    }

    void World::preloadEffects(const ESM::EffectList* effectList)
    {
        for (const ESM::IndexedENAMstruct& effectInfo : effectList->mList)
        {
            const ESM::MagicEffect* effect = mStore.get<ESM::MagicEffect>().find(effectInfo.mData.mEffectID);

            if (MWMechanics::isSummoningEffect(effectInfo.mData.mEffectID))
            {
                preload(mWorldScene.get(), mStore, ESM::RefId::stringRefId("VFX_Summon_Start"));
                preload(mWorldScene.get(), mStore, MWMechanics::getSummonedCreature(effectInfo.mData.mEffectID));
            }

            preload(mWorldScene.get(), mStore, effect->mCasting);
            preload(mWorldScene.get(), mStore, effect->mHit);

            if (effectInfo.mData.mArea > 0)
                preload(mWorldScene.get(), mStore, effect->mArea);
            if (effectInfo.mData.mRange == ESM::RT_Target)
                preload(mWorldScene.get(), mStore, effect->mBolt);
        }
    }

    DetourNavigator::Navigator* World::getNavigator() const
    {
        return mNavigator.get();
    }

    void World::updateActorPath(const MWWorld::ConstPtr& actor, const std::deque<vsg::vec3>& path,
        const DetourNavigator::AgentBounds& agentBounds, const vsg::vec3& start, const vsg::vec3& end) const
    {
        // mRendering->updateActorPath(actor, path, agentBounds, start, end);
    }

    void World::removeActorPath(const MWWorld::ConstPtr& actor) const
    {
        // mRendering->removeActorPath(actor);
    }

    void World::setNavMeshNumberToRender(const std::size_t value)
    {
        mRendering->setNavMeshNumber(value);
    }

    void World::setNavMeshRenderMode(Settings::NavMeshRenderMode value)
    {
        mRendering->setNavMeshMode(value);
    }

    DetourNavigator::AgentBounds World::getPathfindingAgentBounds(const MWWorld::ConstPtr& actor) const
    {
        const MWPhysics::Actor* physicsActor = mPhysics->getActor(actor);
        const DetourNavigator::AgentBounds configuredDefault{ Settings::game().mActorCollisionShapeType,
            Settings::game().mDefaultActorPathfindHalfExtents.get() };
        std::optional<DetourNavigator::AgentBounds> own;
        if (physicsActor != nullptr && actor.isInCell() && !actor.getCell()->isExterior())
            own = DetourNavigator::AgentBounds{ physicsActor->getCollisionShapeType(), physicsActor->getHalfExtents() };
        // Task 0134: a game pack session (neutral stubs in the store) builds its navmesh for the neutral agent size
        std::optional<vsg::vec3> neutral;
        // (the session's flag, not the actor's cell: the player's agent is added before it stands in a cell)
        if (mStore.hasNeutralStubs())
            neutral = Settings::game().mNeutralPathfindHalfExtents.get();
        return choosePathfindingAgentBounds(configuredDefault, own, neutral);
    }

    bool World::hasCollisionWithDoor(
        const MWWorld::ConstPtr& door, const vsg::vec3& position, const vsg::vec3& destination) const
    {
        const auto object = mPhysics->getObject(door);

        if (!object)
            return false;

        const JPH::AABox aabbBounds = object->getShapeInstance()->mCollisionShape->GetLocalBounds();

        vsg::dmat4 toLocal;
        Misc::VsgMath::invert(object->getTransform(), toLocal);
        const JPH::Vec3 localFrom = Misc::Convert::toJolt<JPH::Vec3>(vsg::vec3(toLocal * vsg::dvec3(position)));
        const JPH::Vec3 localTo = Misc::Convert::toJolt<JPH::Vec3>(vsg::vec3(toLocal * vsg::dvec3(destination)));

        // Test the segment between both points against the local shape bounds
        const JPH::RayInvDirection invDirection(localTo - localFrom);
        return JPH::RayAABox(localFrom, invDirection, aabbBounds.mMin, aabbBounds.mMax) <= 1.0f;
    }

    bool World::isAreaOccupiedByOtherActor(const MWWorld::ConstPtr& actor, const vsg::vec3& position) const
    {
        const vsg::vec3 halfExtents = getPathfindingAgentBounds(actor).mHalfExtents;
        const float maxHalfExtent = std::max(halfExtents.x, std::max(halfExtents.y, halfExtents.z));
        const std::array<MWWorld::ConstPtr, 1> ignore{ actor };
        return mPhysics->isAreaOccupiedByOtherActor(position, 2 * maxHalfExtent, ignore, nullptr);
    }

    std::vector<MWWorld::Ptr> World::getAll(const ESM::RefId& id)
    {
        return mWorldModel.getAll(id);
    }

    Misc::Rng::Generator& World::getPrng()
    {
        return mPrng;
    }

    void World::setActorActive(const MWWorld::Ptr& ptr, bool value)
    {
        if (MWPhysics::Actor* const actor = mPhysics->getActor(ptr))
            actor->setActive(value);
    }
}
