#ifndef OPENMW_COMPONENTS_SETTINGS_CATEGORIES_GAME_H
#define OPENMW_COMPONENTS_SETTINGS_CATEGORIES_GAME_H

#include <components/detournavigator/collisionshapetype.hpp>
#include <components/misc/vsgmath.hpp>
#include <components/settings/sanitizerimpl.hpp>
#include <components/settings/settingvalue.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace Settings
{
    struct GameCategory : WithIndex
    {
        using WithIndex::WithIndex;

        SettingValue<int> mShowOwned{ mIndex, "Game", "show owned", makeEnumSanitizerInt({ 0, 1, 2, 3 }) };
        SettingValue<bool> mShowProjectileDamage{ mIndex, "Game", "show projectile damage" };
        SettingValue<bool> mShowMeleeInfo{ mIndex, "Game", "show melee info" };
        SettingValue<bool> mShowEnchantChance{ mIndex, "Game", "show enchant chance" };
        SettingValue<bool> mBestAttack{ mIndex, "Game", "best attack" };
        SettingValue<int> mDifficulty{ mIndex, "Game", "difficulty", makeClampSanitizerInt(-500, 500) };
        // We have to cap it since using high values (larger than 7168) will make some quests harder or impossible to
        // complete (bug #1876)
        SettingValue<int> mActorsProcessingRange{ mIndex, "Game", "actors processing range",
            makeClampSanitizerInt(3584, 7168) };
        SettingValue<bool> mClassicReflectedAbsorbSpellsBehavior{ mIndex, "Game",
            "classic reflected absorb spells behavior" };
        SettingValue<bool> mClassicCalmSpellsBehavior{ mIndex, "Game", "classic calm spells behavior" };
        SettingValue<bool> mShowEffectDuration{ mIndex, "Game", "show effect duration" };
        SettingValue<bool> mPreventMerchantEquipping{ mIndex, "Game", "prevent merchant equipping" };
        SettingValue<bool> mEnchantedWeaponsAreMagical{ mIndex, "Game", "enchanted weapons are magical" };
        SettingValue<bool> mFollowersAttackOnSight{ mIndex, "Game", "followers attack on sight" };
        SettingValue<bool> mCanLootDuringDeathAnimation{ mIndex, "Game", "can loot during death animation" };
        SettingValue<bool> mRebalanceSoulGemValues{ mIndex, "Game", "rebalance soul gem values" };
        SettingValue<bool> mUseAdditionalAnimSources{ mIndex, "Game", "use additional anim sources" };
        SettingValue<bool> mSmoothAnimTransitions{ mIndex, "Game", "smooth animation transitions" };
        SettingValue<bool> mBarterDispositionChangeIsPermanent{ mIndex, "Game",
            "barter disposition change is permanent" };
        SettingValue<int> mStrengthInfluencesHandToHand{ mIndex, "Game", "strength influences hand to hand",
            makeEnumSanitizerInt({ 0, 1, 2 }) };
        SettingValue<bool> mWeaponSheathing{ mIndex, "Game", "weapon sheathing" };
        SettingValue<bool> mShieldSheathing{ mIndex, "Game", "shield sheathing" };
        SettingValue<bool> mAnimatePlacedSceneryKeyframes{ mIndex, "Game", "animate placed scenery keyframes" };
        SettingValue<bool> mOnlyAppropriateAmmunitionBypassesResistance{ mIndex, "Game",
            "only appropriate ammunition bypasses resistance" };
        SettingValue<bool> mUseMagicItemAnimations{ mIndex, "Game", "use magic item animations" };
        SettingValue<bool> mNormaliseRaceSpeed{ mIndex, "Game", "normalise race speed" };
        SettingValue<float> mProjectilesEnchantMultiplier{ mIndex, "Game", "projectiles enchant multiplier",
            makeClampSanitizerFloat(0, 1) };
        SettingValue<bool> mUncappedDamageFatigue{ mIndex, "Game", "uncapped damage fatigue" };
        SettingValue<bool> mTurnToMovementDirection{ mIndex, "Game", "turn to movement direction" };
        SettingValue<bool> mSmoothMovement{ mIndex, "Game", "smooth movement" };
        SettingValue<float> mSmoothMovementPlayerTurningDelay{ mIndex, "Game", "smooth movement player turning delay",
            makeMaxSanitizerFloat(0.01f) };
        SettingValue<bool> mNPCsAvoidCollisions{ mIndex, "Game", "NPCs avoid collisions" };
        SettingValue<bool> mNPCsGiveWay{ mIndex, "Game", "NPCs give way" };
        SettingValue<bool> mSwimUpwardCorrection{ mIndex, "Game", "swim upward correction" };
        SettingValue<float> mSwimUpwardCoef{ mIndex, "Game", "swim upward coef", makeClampSanitizerFloat(-1, 1) };
        SettingValue<bool> mTrainersTrainingSkillsBasedOnBaseSkill{ mIndex, "Game",
            "trainers training skills based on base skill" };
        SettingValue<bool> mAlwaysAllowStealingFromKnockedOutActors{ mIndex, "Game",
            "always allow stealing from knocked out actors" };
        SettingValue<bool> mGraphicHerbalism{ mIndex, "Game", "graphic herbalism" };
        SettingValue<bool> mAllowActorsToFollowOverWaterSurface{ mIndex, "Game",
            "allow actors to follow over water surface" };
        SettingValue<vsg::vec3> mDefaultActorPathfindHalfExtents{ mIndex, "Game", "default actor pathfind half extents",
            makeMaxStrictSanitizerVec3f(vsg::vec3(0, 0, 0)) };
        SettingValue<vsg::vec3> mNeutralPathfindHalfExtents{ mIndex, "Game", "neutral pathfind half extents",
            makeMaxStrictSanitizerVec3f(vsg::vec3(0, 0, 0)) };
        SettingValue<bool> mDayNightSwitches{ mIndex, "Game", "day night switches" };
        SettingValue<DetourNavigator::CollisionShapeType> mActorCollisionShapeType{ mIndex, "Game",
            "actor collision shape type" };
        SettingValue<bool> mPlayerMovementIgnoresAnimation{ mIndex, "Game", "player movement ignores animation" };
        SettingValue<bool> mFootPlanting{ mIndex, "Game", "foot planting" };
        SettingValue<bool> mFootLock{ mIndex, "Game", "foot lock" };
        SettingValue<bool> mLookAt{ mIndex, "Game", "look at" };
        SettingValue<bool> mSmootherTurns{ mIndex, "Game", "smoother turns" };
        SettingValue<std::string> mInertialLocomotion{ mIndex, "Game", "inertial locomotion" };
        SettingValue<bool> mInertialLocomotionNpcs{ mIndex, "Game", "inertial locomotion npcs" };
        SettingValue<bool> mInertialStrideSync{ mIndex, "Game", "inertial stride sync" };
        SettingValue<bool> mEnableAuthoredTransitions{ mIndex, "Game", "enable authored transitions" };
        SettingValue<bool> mProceduralLean{ mIndex, "Game", "procedural lean" };
        SettingValue<float> mLeanScale{ mIndex, "Game", "lean scale", makeClampSanitizerFloat(0.0f, 3.0f) };
        SettingValue<bool> mCreativeMotionAnimation{ mIndex, "Game", "creativemotion animation" };
        SettingValue<bool> mCreativeMotionAnimationCompare{ mIndex, "Game", "creativemotion animation compare" };
        SettingValue<bool> mCreativeMotionAnimationDebug{ mIndex, "Game", "creativemotion animation debug" };
        SettingValue<float> mCreativeMotionAnimationTransition{ mIndex, "Game", "creativemotion animation transition",
            makeMaxSanitizerFloat(0.0f) };
        SettingValue<std::string> mCreativeMotionPreset{ mIndex, "Game", "creativemotion preset" };
        SettingValue<bool> mCreativeMotionStyleLayer{ mIndex, "Game", "creativemotion style layer" };
        SettingValue<bool> mCreativeMotionTransitionRules{ mIndex, "Game", "creativemotion transition rules" };
        SettingValue<std::string> mCreativeMotionDefaultStyle{ mIndex, "Game", "creativemotion default style" };
        SettingValue<bool> mExtensionDebugDraw{ mIndex, "Game", "extension debug draw" };
        SettingValue<bool> mExtensionProfiler{ mIndex, "Game", "extension profiler" };
        SettingValue<bool> mNeutralWorld{ mIndex, "Game", "neutral world" };
        SettingValue<bool> mNeutralPreloadModels{ mIndex, "Game", "neutral preload models" };
        SettingValue<bool> mNeutralSaves{ mIndex, "Game", "neutral saves" };
        SettingValue<bool> mNeutralActors{ mIndex, "Game", "neutral actors" };
        SettingValue<bool> mNeutralInventory{ mIndex, "Game", "neutral inventory" };
        SettingValue<bool> mNeutralActorIdles{ mIndex, "Game", "neutral actor idles" };
        SettingValue<bool> mNeutralCombat{ mIndex, "Game", "neutral combat" };
        SettingValue<bool> mNeutralSpellEffects{ mIndex, "Game", "neutral spell effects" };
        SettingValue<bool> mNeutralFireEffects{ mIndex, "Game", "neutral fire effects" }; // task 0359
        SettingValue<bool> mNeutralFireParticles{ mIndex, "Game", "neutral fire particles" }; // task 0359 stage b
        SettingValue<bool> mNeutralSoftEffects{ mIndex, "Game", "neutral soft effects" }; // task 0439
        SettingValue<bool> mNeutralDirectionalMaterials{ mIndex, "Game", "neutral directional materials" }; // task 0460
        SettingValue<bool> mNeutralEffectLighting{ mIndex, "Game", "neutral effect lighting" }; // task 0447
        SettingValue<bool> mNeutralObjectAnimations{ mIndex, "Game", "neutral object animations" }; // task 0232
        SettingValue<bool> mNeutralActorLocomotion{ mIndex, "Game", "neutral actor locomotion" };
        SettingValue<bool> mNeutralActorWalkThrough{ mIndex, "Game", "neutral actor walk through" };
        SettingValue<bool> mNeutralActorLongPaths{ mIndex, "Game", "neutral actor long paths" };
        SettingValue<bool> mNeutralPlayerBody{ mIndex, "Game", "neutral player body" };
        SettingValue<bool> mNeutralActorProcessLevels{ mIndex, "Game", "neutral actor process levels" };
        SettingValue<bool> mNeutralLipSync{ mIndex, "Game", "neutral lip sync" };
        SettingValue<bool> mNeutralWeather{ mIndex, "Game", "neutral weather" };
        SettingValue<int> mNeutralWeatherCloudLayers{ mIndex, "Game", "neutral weather cloud layers",
            makeClampSanitizerInt(0, 8) };
        SettingValue<bool> mNeutralWeatherImageSpace{ mIndex, "Game", "neutral weather image space" };
        SettingValue<bool> mNeutralImageSpaceEffects{ mIndex, "Game", "neutral image space effects" };
        SettingValue<bool> mNeutralCellImageSpace{ mIndex, "Game", "neutral cell image space" }; // task 0355 c
        SettingValue<bool> mNeutralInteriorFog{ mIndex, "Game", "neutral interior fog" }; // task 0355 d
        SettingValue<bool> mNeutralFogGradient{ mIndex, "Game", "neutral fog gradient" }; // task 0362 item 1
        SettingValue<bool> mNeutralAmbientCube{ mIndex, "Game", "neutral ambient cube" }; // task 0355 e
        SettingValue<bool> mNeutralWeatherAmbientCube{ mIndex, "Game", "neutral weather ambient cube" }; // task 0355 k
        SettingValue<bool> mNeutralInteriorSun{ mIndex, "Game", "neutral interior sun" }; // task 0355 f
        // Task 0361: a game pack's exterior lifted by an exposure at dusk and night, in stops (0 is off).
        SettingValue<float> mNeutralWeatherNightExposure{ mIndex, "Game", "neutral weather night exposure",
            makeClampSanitizerFloat(0.f, 3.f) };
        // Task 0361: the volumetric fog of a game pack's interior, as a share of the density and of the lamps'
        // scattering.
        SettingValue<float> mNeutralInteriorVolumetricsDensity{ mIndex, "Game", "neutral interior volumetrics density",
            makeClampSanitizerFloat(0.f, 4.f) };
        SettingValue<float> mNeutralInteriorVolumetricsLamps{ mIndex, "Game", "neutral interior volumetrics lamps",
            makeClampSanitizerFloat(0.f, 4.f) };
        SettingValue<bool> mNeutralWeatherVolumetrics{ mIndex, "Game", "neutral weather volumetrics" }; // task 0375
        SettingValue<bool> mNeutralLightFade{ mIndex, "Game", "neutral light fade" }; // task 0355 j
        SettingValue<bool> mNeutralLightFadeGain{ mIndex, "Game", "neutral light fade gain" }; // task 0355 stage b
        SettingValue<bool> mNeutralSkinTint{ mIndex, "Game", "neutral skin tint" }; // task 0441
        SettingValue<bool> mNeutralHairColour{ mIndex, "Game", "neutral hair colour" }; // task 0446
        SettingValue<bool> mNeutralActorIdleFidgets{ mIndex, "Game", "neutral actor idle fidgets" }; // task 0361
        SettingValue<bool> mNeutralActorLookAt{ mIndex, "Game", "neutral actor look at" }; // task 0445
        SettingValue<bool> mNeutralActorTalkGestures{ mIndex, "Game", "neutral actor talk gestures" }; // task 0452
        SettingValue<bool> mNeutralActorTurnClips{ mIndex, "Game", "neutral actor turn clips" }; // task 0454
        SettingValue<bool> mNeutralPlayerSpeeds{ mIndex, "Game", "neutral player speeds" }; // task 0361e
        SettingValue<bool> mNeutralLightFlicker{ mIndex, "Game", "neutral light flicker" }; // task 0355 stage h
        SettingValue<bool> mNeutralLightMovement{ mIndex, "Game", "neutral light movement" }; // task 0362 item 2
        SettingValue<float> mNeutralLightFlickerStrength{ mIndex, "Game", "neutral light flicker strength",
            makeClampSanitizerFloat(0.f, 2.f) }; // task 0375 follow-up
        // Task 0376 stage b: Skyrim's light sum for a game pack's surfaces, and its numbers.
        SettingValue<std::string> mNeutralLightModel{ mIndex, "Game", "neutral light model",
            makeEnumSanitizerString({ "linear", "display" }) };
        SettingValue<float> mNeutralLightFalloffExponent{ mIndex, "Game", "neutral light falloff exponent",
            makeClampSanitizerFloat(0.25f, 8.f) };
        SettingValue<float> mNeutralLightDisplayRadiusScale{ mIndex, "Game", "neutral light display radius scale",
            makeClampSanitizerFloat(0.05f, 10.f) };
        SettingValue<float> mNeutralLightLampScale{ mIndex, "Game", "neutral light lamp scale",
            makeClampSanitizerFloat(0.f, 10.f) };
        SettingValue<float> mNeutralLightAmbientScale{ mIndex, "Game", "neutral light ambient scale",
            makeClampSanitizerFloat(0.f, 10.f) };
        SettingValue<float> mNeutralLightSunScale{ mIndex, "Game", "neutral light sun scale",
            makeClampSanitizerFloat(0.f, 10.f) };
        SettingValue<bool> mNeutralExternalEmittance{ mIndex, "Game", "neutral external emittance" }; // task 0376
        SettingValue<bool> mNeutralWaterTypes{ mIndex, "Game", "neutral water types" }; // task 0403
        SettingValue<float> mNeutralImageSpaceTintScale{ mIndex, "Game", "neutral image space tint scale",
            makeClampSanitizerFloat(0.f, 1.f) }; // task 0376
        SettingValue<float> mNeutralImageSpaceNightTintScale{ mIndex, "Game", "neutral image space night tint scale",
            makeClampSanitizerFloat(0.f, 1.f) }; // task 0431
        SettingValue<float> mNeutralImageSpaceSaturationScale{ mIndex, "Game", "neutral image space saturation scale",
            makeClampSanitizerFloat(0.f, 1.f) }; // task 0434
        SettingValue<float> mNeutralWeatherAmbientCubeChroma{ mIndex, "Game", "neutral weather ambient cube chroma",
            makeClampSanitizerFloat(0.f, 1.f) }; // task 0434
        SettingValue<bool> mNeutralLightTypes{ mIndex, "Game", "neutral light types" }; // task 0355 stage g
        SettingValue<bool> mNeutralWorldMaterials{ mIndex, "Game", "neutral world materials" };
        SettingValue<bool> mNeutralHavokCollision{ mIndex, "Game", "neutral havok collision" };
        SettingValue<bool> mNeutralTreeSway{ mIndex, "Game", "neutral tree sway" };
        SettingValue<float> mNeutralTreeSwayStrength{ mIndex, "Game", "neutral tree sway strength",
            makeClampSanitizerFloat(0.f, 2.5f) }; // task 0392
        SettingValue<bool> mNeutralTerrainLayers{ mIndex, "Game", "neutral terrain layers" };
        SettingValue<bool> mNeutralGrass{ mIndex, "Game", "neutral grass" };
        SettingValue<bool> mNeutralFarSea{ mIndex, "Game", "neutral far sea" }; // task 0428
    };
}

#endif
