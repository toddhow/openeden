#include "skyrimclipmeta.hpp"

#include <map>
#include <mutex>

#include <components/debug/debuglog.hpp>
#include <components/havokpack/standingturn.hpp>
#include <components/vfs/pathutil.hpp>

namespace MWRender::SkyrimClipMeta
{
    namespace
    {
        struct Project
        {
            HavokPack::AnimationProject mProject;
            HavokPack::MotionTable mMotion;
            std::string mFailure;
        };

        std::string readText(const VFS::Manager& vfs, const std::string& path)
        {
            Files::IStreamPtr stream = vfs.get(VFS::Path::toNormalized(path));
            if (!stream)
                throw HavokPack::Error("the file '" + path + "' is not in the VFS");
            std::string text;
            char buffer[65536];
            while (stream->read(buffer, sizeof(buffer)) || stream->gcount() > 0)
            {
                text.append(buffer, static_cast<std::size_t>(stream->gcount()));
                if (text.size() > 64u * 1024u * 1024u)
                    throw HavokPack::Error("the file '" + path + "' is too large");
            }
            return text;
        }

        std::mutex sProjectMutex;

        std::shared_ptr<const Project> projectFor(const VFS::Manager& vfs, bool female, const std::string& creature)
        {
            // Keyed by the sidecar's name: a person's two projects and every creature's (task 0212).
            static std::map<std::string, std::shared_ptr<const Project>> sCache;
            const std::lock_guard lock(sProjectMutex);
            const std::string name = !creature.empty() ? creature : female ? "defaultfemale" : "defaultmale";
            const auto found = sCache.find(name);
            if (found != sCache.end())
                return found->second;
            auto project = std::make_shared<Project>();
            try
            {
                project->mProject
                    = HavokPack::readAnimationProject(readText(vfs, "meshes/animationdata/" + name + ".txt"));
                project->mMotion = HavokPack::readMotionTable(
                    readText(vfs, "meshes/animationdata/boundanims/anims_" + name + ".txt"));
            }
            catch (const std::exception& e)
            {
                project->mFailure = e.what();
            }
            sCache.emplace(name, project);
            return project;
        }
    }

    std::vector<std::string> sidecarAliases(std::string_view clipStem)
    {
        std::string lower(clipStem);
        for (char& c : lower)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c + 32);
        std::vector<std::string> out;
        if (lower == "shd_blockbash")
            out.push_back("Shd_Bash");
        else if (lower == "shd_blockbashpower")
            out.push_back("shd_BashPower");
        // Task 0246: the falmer's hand-to-hand attack files are played by `H2H_Attack<n>_Clip`.
        if (lower == "h2hattack1" || lower == "h2hattack2")
            out.push_back("H2H_Attack" + lower.substr(9) + "_Clip");
        // Task 0253: the dragon's generators are named `CLIP_<...>` (the sidecar of dragonproject), not like their
        // files.
        struct DragonAlias
        {
            const char* mStem;
            const char* mGenerator;
        };
        static const DragonAlias kDragonAliases[] = {
            { "ground_bite", "CLIP_Ground_Combat_Attack_Bite" },
            { "ground_biteleft", "CLIP_Ground_Combat_Attack_Bite_Left" },
            { "ground_biteright", "CLIP_Ground_Combat_Attack_Bite_Right" },
            { "ground_tailwhip", "CLIP_Ground_Combat_Attack_Tail" },
            { "ground_tailwhipleft", "CLIP_Ground_Combat_Attack_Tail_Left" },
            { "ground_tailwhipright", "CLIP_Ground_Combat_Attack_Tail_Right" },
            { "ground_wingswipeleft", "CLIP_Ground_Combat_Attack_Wing_Left" },
            { "ground_wingswiperight", "CLIP_Ground_Combat_Attack_Wing_Right" },
            { "ground_exhalefirebreath", "CLIP_Shout_Exhale_Firebreath" },
            { "ground_exhalefireball", "CLIP_Shout_Exhale_Fireball" },
            { "shout_flightexhaleflame", "CLIP_Flight_Shout_Exhale_Firebreath" },
            { "mtforwardground", "CLIP_Ground_Locomotion_Forward" },
        };
        for (const DragonAlias& alias : kDragonAliases)
            if (lower == alias.mStem)
                out.push_back(alias.mGenerator);
        // Task 0259: the werewolf's generators are `WW <Clip>.hkx` and `WW <Clip>.hkx00` to `.hkx10` for the file
        // `ww_<clip>`; the first with the clip's duration wins (linkClip checks it).
        if (lower.rfind("ww_", 0) == 0 && lower.size() > 3)
        {
            const std::string rest = lower.substr(3);
            // the two fast attacks are generators `WW Attack<Side>FastLow.hkx` (VERIFIED by duration, 1.33333 s)
            if (rest == "attackleftfast" || rest == "attackrightfast")
                out.push_back("ww " + rest + "low.hkx");
            out.push_back("ww " + rest + ".hkx");
            // Task 0279: the file `ww_attackright` (1.26667 s) is the generator `AttackRightPower_State` (cache block
            // 12, speed 1.1, HitFrame at 0.232 s): the right power attack.
            if (rest == "attackright")
                out.push_back("AttackRightPower_State");
            for (int i = 0; i <= 10; ++i)
                out.push_back("ww " + rest + ".hkx" + (i < 10 ? "0" : "") + std::to_string(i));
        }
        // Task 0301: the chaurus's spit is the file `attack_releasespit`, played by the generator `Attack_CastingA`
        // (1.16667 s, MLh_SpellFire_Event at 0.1 s) of chaurusproject.
        if (lower == "attack_releasespit")
            out.push_back("Attack_CastingA");
        out.push_back(std::string(clipStem) + "NPC");
        return out;
    }

    std::shared_ptr<const HavokPack::ClipMeta> makeClipMeta(const HavokPack::AnimationProject& project,
        const HavokPack::MotionTable& motion, std::string_view clipStem, float duration)
    {
        auto meta = std::make_shared<HavokPack::ClipMeta>();
        meta->mDuration = duration;
        HavokPack::ClipLink link = HavokPack::linkClip(project, motion, clipStem, duration);
        // Task 0214: some clip files are played by a generator of another name (2hw_attackright by
        // `2HW_AttackRightNPC`, shd_blockbash by `Shd_Bash`). Tried only when nothing has the stem's own name, and
        // always under the same duration check, so a clip that already had events keeps exactly them.
        if (link.mClips.empty())
        {
            for (const std::string& alias : sidecarAliases(clipStem))
            {
                link = HavokPack::linkClip(project, motion, alias, duration);
                if (!link.mClips.empty())
                    break;
            }
        }
        if (!link.mClips.empty())
        {
            const HavokPack::SidecarClip& clip = *link.mClips.front();
            meta->mSpeed = clip.mPlaybackSpeed;
            for (const HavokPack::ClipEvent& event : clip.mEvents)
                meta->mEvents.push_back({ event.mName, event.mTime });
        }
        // Task 0454: the root turn of the clip, for the turn clips (a clip with none keeps the list empty).
        if (link.mMotion != nullptr && !link.mMotion->mRotation.empty())
            meta->mRootYaw = HavokPack::StandingTurn::unwrapRootYaw(link.mMotion->mRotation);
        meta->sortEvents();
        return meta;
    }

    MetaFuture loadAsync(const VFS::Manager& vfs, bool female, std::string clipStem, SkyrimIdle::ClipFuture clip)
    {
        return loadAsync(vfs, female, std::string(), std::move(clipStem), std::move(clip));
    }

    MetaFuture loadAsync(const VFS::Manager& vfs, bool female, const std::string& creatureProject, std::string clipStem,
        SkyrimIdle::ClipFuture clip)
    {
        return std::async(std::launch::async,
            [&vfs, female, creatureProject, stem = std::move(clipStem), clip = std::move(clip)] {
                std::shared_ptr<const HavokPack::ClipMeta> result;
                try
                {
                    const auto decoded = clip.get();
                    if (!decoded)
                        return result;
                    const auto project = projectFor(vfs, female, creatureProject);
                    if (!project->mFailure.empty())
                        Log(Debug::Warning)
                            << "Skyrim combat clip " << stem << ": no sidecar events: " << project->mFailure;
                    result = makeClipMeta(project->mProject, project->mMotion, stem, decoded->mClip.mDuration);
                }
                catch (const std::exception& e)
                {
                    Log(Debug::Warning) << "Skyrim combat clip " << stem << ": " << e.what();
                }
                return result;
            })
            .share();
    }
}
