#include "game_skyrimse/appearance.hpp"
#include "game_skyrimse/dragons.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <string_view>

namespace game_skyrimse
{
    namespace
    {
        using openeden::sdk::game::ActorAppearance;
        using openeden::sdk::game::ActorPart;
        using openeden::sdk::game::ActorPartKind;

        constexpr std::string_view kMeshRoot = "meshes\\";

        bool fits(const std::string& path, const AppearanceLimits& limits)
        {
            return !path.empty() && path.size() <= limits.mMaxPathBytes;
        }

        // A head part, then the extra parts it names (HNAM), depth first, each part once.
        void addHeadPart(const ActorIndex& index, FormId id, std::uint32_t depth, const AppearanceLimits& limits,
            std::set<FormId>& seen, ActorAppearance& out)
        {
            if (out.parts.size() >= limits.mMaxParts || !seen.insert(id).second)
                return;
            const HeadPartRecord* head = index.headPart(id);
            if (head == nullptr)
                return;
            if (fits(head->mModel, limits))
            {
                ActorPart part;
                part.modelPath = head->mModel;
                part.kind = ActorPartKind::HeadPart;
                part.headPartType = head->mType;
                out.parts.push_back(std::move(part));
            }
            if (depth >= limits.mMaxHeadPartDepth)
                return;
            for (FormId extra : head->mExtraParts)
                addHeadPart(index, extra, depth + 1, limits, seen, out);
        }
    }

    namespace
    {
        constexpr std::uint32_t kShieldSlot = 0x200; // BOD2 slot 39, as ArmourSlot::Shield of combat_stats.hpp
        constexpr unsigned kMaxHeldListDepth = 4;
        constexpr std::size_t kMaxHeldItems = 1024;

        // A weapon the actor can fight with: both of its records read, melee, not hand to hand (1 to 6).
        bool isFightingLook(const WeaponLook& w)
        {
            return w.mHasData && w.mHasDnam && w.mAnimType >= 1 && w.mAnimType <= 6;
        }
    }

    bool resolveHeldGear(
        const ActorIndex& index, FormId npc, std::uint32_t variation, std::uint16_t level, HeldGear& out)
    {
        out = {};
        ActorIndex::Resolved resolved;
        if (index.resolve(npc, level, variation, resolved) != ActorIndex::ResolveStatus::Ok)
            return false;
        const ActorNpc* traits = index.npc(resolved.mTraitsFrom);
        const ActorNpc* own = index.npc(npc);
        const Sex sex = traits != nullptr ? traits->sex() : (own != nullptr ? own->sex() : Sex::Male);

        struct Pending
        {
            FormId mItem;
            unsigned mDepth;
        };
        std::vector<Pending> work;
        for (const InventoryEntry& entry : resolved.mInventory)
            if (entry.mCount > 0)
                work.push_back({ entry.mItem, 0 });
        if (const OutfitRecord* outfit = index.outfit(resolved.mDefaultOutfit))
            for (const FormId item : outfit->mItems)
                work.push_back({ item, 0 });
        std::reverse(work.begin(), work.end()); // taken from the back in the listed order

        const WeaponLook* weapon = nullptr;
        const ArmorExtra* shield = nullptr;
        std::size_t looked = 0;
        while (!work.empty() && looked++ < kMaxHeldItems)
        {
            const Pending item = work.back();
            work.pop_back();
            if (const WeaponLook* look = index.weaponLook(item.mItem))
            {
                if (isFightingLook(*look)
                    && (weapon == nullptr || look->mDamage > weapon->mDamage
                        || (look->mDamage == weapon->mDamage && look->mCommon.mId < weapon->mCommon.mId)))
                    weapon = look;
            }
            else if (const ArmorExtra* armor = index.armor(item.mItem))
            {
                if ((armor->mSlotMask & kShieldSlot) != 0
                    && (shield == nullptr || armor->mRating > shield->mRating
                        || (armor->mRating == shield->mRating && armor->mCommon.mId < shield->mCommon.mId)))
                    shield = armor;
            }
            else if (item.mDepth < kMaxHeldListDepth)
            {
                const LeveledList* list = index.leveledList(item.mItem);
                if (list != nullptr && (list->mFlags & LeveledFlags::UseAll) != 0)
                {
                    for (auto it = list->mEntries.rbegin(); it != list->mEntries.rend(); ++it)
                        if (it->mLevel <= level)
                            work.push_back({ it->mReference, item.mDepth + 1 });
                }
                else if (const LeveledEntry* entry = index.pickLeveled(item.mItem, level, variation))
                    work.push_back({ entry->mReference, item.mDepth + 1 });
            }
        }

        if (weapon != nullptr && !weapon->mModel.empty())
        {
            out.mWeapon = weapon->mCommon.mId;
            out.mWeaponModel = weapon->mModel;
            out.mWeaponType = weapon->mAnimType;
        }
        const bool twoHanded = weapon != nullptr && (weapon->mAnimType == 5 || weapon->mAnimType == 6);
        if (shield != nullptr && !twoHanded)
        {
            // The first addon that fits the race (as an outfit's pieces are).
            for (const FormId armatureId : shield->mArmatures)
            {
                const ArmatureRecord* addon = index.armature(armatureId);
                if (addon != nullptr && addon->appliesTo(resolved.mRace) && !addon->model(sex).empty())
                {
                    out.mShield = shield->mCommon.mId;
                    out.mShieldModel = addon->model(sex);
                    break;
                }
            }
        }
        return true;
    }

    std::string faceGeometryPath(FormId npc, const LoadOrder& order)
    {
        if (npc == kNullFormId)
            return {};
        const std::optional<std::string> plugin = order.nameOfId(npc);
        if (!plugin)
            return {};
        const bool light = (npc >> 24) == 0xFEu;
        const std::uint32_t local = light ? (npc & 0xFFFu) : (npc & 0xFFFFFFu);
        char digits[9];
        std::snprintf(digits, sizeof digits, "%08x", static_cast<unsigned>(local));
        return "meshes\\actors\\character\\facegendata\\facegeom\\" + *plugin + "\\" + digits + ".nif";
    }

    std::array<float, 3> skinTintFromTone(const std::array<float, 3>& tone)
    {
        std::array<float, 3> out{};
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = std::isfinite(tone[c]) ? std::clamp(tone[c] * 2.0f, 0.0f, 1.0f) : 1.0f;
        return out;
    }

    std::array<float, 3> skinTintFromToneWide(const std::array<float, 3>& tone)
    {
        std::array<float, 3> out{};
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = std::isfinite(tone[c]) ? std::clamp(tone[c] * 2.0f, 0.0f, kSkinTintMax) : 1.0f;
        return out;
    }

    std::array<float, 3> hairTintFromColour(const std::array<std::uint8_t, 4>& rgba)
    {
        std::array<float, 3> out{};
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = static_cast<float>(rgba[c]) / 255.0f * kHairTintScale;
        return out;
    }

    bool makeActorAppearance(const ActorIndex& index, FormId npc, std::uint32_t variation, ActorAppearance& out,
        std::string& error, const AppearanceLimits& limits, const FaceFileProbe* face)
    {
        out = {};
        ActorIndex::Resolved resolved;
        switch (index.resolve(npc, kAppearanceLevel, variation, resolved))
        {
            case ActorIndex::ResolveStatus::Ok:
                break;
            case ActorIndex::ResolveStatus::UnknownNpc:
                error = "the form is not a known NPC_";
                return false;
            case ActorIndex::ResolveStatus::Cycle:
                error = "the NPC's template chain leads back to itself";
                return false;
            case ActorIndex::ResolveStatus::TooDeep:
                error = "the NPC's template chain is too deep";
                return false;
            case ActorIndex::ResolveStatus::BrokenLink:
                error = "the NPC's template chain names something that is not an NPC_ or a usable leveled list";
                return false;
        }
        // The sex comes with the traits (a templated NPC takes its template's), else the NPC's own.
        const ActorNpc* traits = index.npc(resolved.mTraitsFrom);
        const ActorNpc* own = index.npc(npc);
        const Sex sex = traits != nullptr ? traits->sex() : own->sex();
        const RaceRecord* race = index.race(resolved.mRace);
        if (race == nullptr)
        {
            error = "the NPC's race is not a known RACE";
            return false;
        }
        // Task 0212: a creature race often names one skeleton and one model for both sexes (the field of the other sex
        // is empty or missing); with `creatures` on the sex that has none takes the other's.
        const Sex otherSex = sex == Sex::Male ? Sex::Female : Sex::Male;
        const bool creatureFallback = limits.mCreatures && !fits(race->skeleton(sex), limits);
        const Sex skeletonSex = creatureFallback ? otherSex : sex;
        if (!fits(race->skeleton(skeletonSex), limits))
        {
            error = "the race has no skeleton model for this sex";
            return false;
        }
        out.skeletonPath = race->skeleton(skeletonSex);
        out.female = sex == Sex::Female;
        if (const ActorNpc* tone = traits != nullptr ? traits : own; tone != nullptr && tone->mSkinTone)
        {
            out.hasSkinTint = true;
            out.skinTint = skinTintFromToneWide(*tone->mSkinTone);
        }
        // Task 0446: the hair colour (HCLF) of the NPC the traits come from, else its race's default for the sex.
        {
            const ActorNpc* looks = traits != nullptr ? traits : own;
            FormId colourId = looks != nullptr ? looks->mHairColor : kNullFormId;
            if (colourId == kNullFormId)
                colourId = race->mDefaultHairColor[sex == Sex::Male ? 0 : 1];
            if (const ColorFormRecord* colour = index.colorForm(colourId); colour != nullptr && colour->mHasColor)
            {
                out.hasHairColour = true;
                out.hairColour = hairTintFromColour(colour->mRgba);
            }
        }
        const CreatureProfile* creature = limits.mCreatures ? creatureProfileFor(out.skeletonPath) : nullptr;
        if (creature == nullptr && limits.mCreatures && limits.mDragons)
            creature = dragons::dragonProfileFor(out.skeletonPath); // task 0253

        // The height: the race's for this sex times the NPC's own (NAM6) of the NPC the traits come from.
        {
            const ActorNpc* looks = traits != nullptr ? traits : own;
            const float raceHeight = race->mHeight[sex == Sex::Male ? 0 : 1];
            const float own6 = looks != nullptr && looks->mHeight ? *looks->mHeight : 1.0f;
            const float scale = raceHeight * own6;
            // A NaN fails both comparisons of std::clamp's order, so test it first.
            out.heightScale = std::isfinite(scale) ? std::clamp(scale, kMinHeightScale, kMaxHeightScale) : 1.0f;
        }
        if (creature != nullptr)
        {
            // Task 0212: the capsule of an animal is its own size, not a person's times the race height.
            out.heightScale = creature->mCapsuleHeight / kCreatureReferenceHeight;
            out.capsuleRadius = creature->mCapsuleRadius; // task 0246: 0 keeps the core's own
            out.animationProject = std::string(creature->mProject);
            out.idleClip = std::string(creature->mIdle);
            out.walkClip = std::string(creature->mWalk);
            out.runClip = std::string(creature->mRun);
            out.walkSpeed = creature->mWalkSpeed;
            out.runSpeed = creature->mRunSpeed;
            out.walkStride = creature->mWalkStride;
            out.runStride = creature->mRunStride;
        }

        // The outfit first: its slots decide which skin parts are covered.
        std::vector<ActorPart> worn;
        std::uint32_t covered = 0;
        for (const ActorIndex::WornModel& model :
            index.wornModels(resolved.mDefaultOutfit, resolved.mRace, sex, kAppearanceLevel, variation))
        {
            if (!fits(model.mModel, limits))
                continue;
            ActorPart part;
            part.modelPath = model.mModel;
            part.kind = ActorPartKind::Armor;
            part.slotMask = model.mSlotMask;
            covered |= model.mSlotMask;
            worn.push_back(std::move(part));
        }

        // The skin: the NPC's own (WNAM) or the race's, every addon that fits the race and is not covered.
        const FormId skinId = resolved.mSkin != kNullFormId ? resolved.mSkin : race->mSkin;
        if (const ArmorExtra* skin = index.armor(skinId))
        {
            for (FormId armatureId : skin->mArmatures)
            {
                const ArmatureRecord* addon = index.armature(armatureId);
                if (addon == nullptr || !addon->appliesTo(resolved.mRace) || (addon->mSlotMask & covered) != 0)
                    continue;
                const bool ownModel = fits(addon->model(sex), limits);
                if (!ownModel && !(limits.mCreatures && fits(addon->model(otherSex), limits)))
                    continue;
                ActorPart part;
                part.modelPath = ownModel ? addon->model(sex) : addon->model(otherSex);
                part.kind = ActorPartKind::Skin;
                part.slotMask = addon->mSlotMask;
                out.parts.push_back(std::move(part));
            }
        }
        for (ActorPart& part : worn)
            out.parts.push_back(std::move(part));

        // The NPC's own pre-built face (facegen) holds its head parts already morphed and coloured, so it replaces
        // them. The file belongs to the NPC the looks come from (a template's, when the traits are templated).
        bool faced = false;
        if (face != nullptr && face->mOrder != nullptr && face->mExists && out.parts.size() < limits.mMaxParts)
        {
            const std::string path = faceGeometryPath(resolved.mTraitsFrom, *face->mOrder);
            if (fits(path, limits) && face->mExists(path))
            {
                ActorPart part;
                // Part models are named relative to the mesh root (as every other part), the existence test is not.
                part.modelPath = path.substr(kMeshRoot.size());
                part.kind = ActorPartKind::Face;
                out.parts.push_back(std::move(part));
                faced = true;
            }
        }
        if (!faced)
        {
            std::set<FormId> seen;
            for (FormId head : resolved.mHeadParts)
                addHeadPart(index, head, 0, limits, seen, out);
        }

        // Task 0220: what the actor holds. A shield is not a skinned part, so it leaves the part list for its own
        // field.
        if (limits.mHeldGear && creature == nullptr)
        {
            HeldGear held;
            if (resolveHeldGear(index, npc, variation, kAppearanceLevel, held))
            {
                if (fits(held.mWeaponModel, limits))
                {
                    out.heldWeaponModel = held.mWeaponModel;
                    out.heldWeaponType = held.mWeaponType;
                }
                if (fits(held.mShieldModel, limits))
                    out.heldShieldModel = held.mShieldModel;
            }
            if (!out.heldShieldModel.empty())
                out.parts.erase(std::remove_if(out.parts.begin(), out.parts.end(),
                                    [](const ActorPart& part) {
                                        return part.kind == ActorPartKind::Armor && (part.slotMask & kShieldSlot) != 0;
                                    }),
                    out.parts.end());
        }

        if (out.parts.size() > limits.mMaxParts)
            out.parts.resize(limits.mMaxParts);
        error.clear();
        return true;
    }
}
