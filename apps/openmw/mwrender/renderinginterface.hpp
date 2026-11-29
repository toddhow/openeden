#ifndef GAME_RENDERING_INTERFACE_H
#define GAME_RENDERING_INTERFACE_H

#include <array>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <components/esm/position.hpp>
#include <components/havokpack/clipevents.hpp>

#include <openeden/game/actor_appearance.hpp>
#include <openeden/game/paired_animation.hpp>

#include "../mwphysics/ragdolltypes.hpp"
#include "../mwworld/ptr.hpp"

namespace MWRender
{
    struct RenderingInterface
    {
        virtual void insertModel(const MWWorld::Ptr& ptr, const std::string& model, bool allowLight = true) = 0;
        virtual void insertNPC(const MWWorld::Ptr& ptr) = 0;
        virtual void insertCreature(const MWWorld::Ptr& ptr, const std::string& model, bool weaponsShields) = 0;
        RenderingInterface& getObjects() { return *this; } // vsgopenmw-delete-me
        virtual ~RenderingInterface() {}

        // Declared after the destructor on purpose: a virtual added before it would move the destructor's slot.
        /// Draws a game pack's actor (task 0121, decision 0017): its skeleton and skinned parts in the rest pose. The
        /// default does nothing, so an implementation that has no neutral actors needs no change.
        virtual void insertNeutralActor(
            const MWWorld::Ptr& /*ptr*/, const openeden::sdk::game::ActorAppearance& /*appearance*/)
        {
        }

        /// Task 0146 (`[Game] neutral lip sync`): moves the mouth of a drawn neutral actor: the 16 viseme weights in
        /// 0..1 (the head's morphs Aah, BigAah, BMP, ChJSh, DST, Eee, Eh, FV, I, K, N, Oh, OohQ, R, Th, W). Does
        /// nothing for an object that has no head morph. Main thread.
        virtual void setNeutralMouth(const MWWorld::Ptr& /*ptr*/, const std::array<float, 16>& /*visemes*/) {}

        /// Task 0148 (`[Game] neutral actor locomotion`): the measured ground speed (units a second) of a drawn neutral
        /// actor, from the physics side. Does nothing for an object without a locomotion controller. Main thread; no
        /// allocation.
        virtual void setNeutralActorSpeed(const MWWorld::Ptr& /*ptr*/, float /*unitsPerSecond*/) {}

        /// Task 0135 stage S6b: the pose of a drawn neutral actor on furniture: loops the named clip (a file under the
        /// actor's animations folder, no extension; `perSex` when it is in the male/female sub-folder) over the idle,
        /// an empty name takes the pose off. Does nothing for an object without a pose controller. Main thread.
        virtual void setNeutralActorPose(const MWWorld::Ptr& /*ptr*/, std::string_view /*clip*/, bool /*perSex*/) {}

        /// Task 0445 (`[Game] neutral actor look at`): the head, neck and spine of a drawn neutral person turn toward
        /// (yaw, pitch) radians in the actor's own model space (+Y forward, yaw positive to the left); `has` false
        /// eases them back to straight ahead. Does nothing for an object without a look-at controller. Main thread; no
        /// allocation.
        virtual void setNeutralActorGaze(const MWWorld::Ptr& /*ptr*/, bool /*has*/, float /*yaw*/, float /*pitch*/) {}

        /// Task 0452 (`[Game] neutral actor talk gestures`): a drawn standing neutral person plays the named gesture
        /// clip once over its idle (a file under the animations folder, no extension; `shared` when it is not in the
        /// male/female sub-folder). Dropped while a gesture is still playing; does nothing for an object that has no
        /// locomotion controller. Main thread.
        virtual void playNeutralActorGesture(const MWWorld::Ptr& /*ptr*/, std::string_view /*name*/, bool /*shared*/) {}
        /// Task 0454 (`[Game] neutral actor turn clips`): the drawn body of a standing neutral person turns from
        /// heading `from` to heading `to` (radians, ESM::Position convention; `base` has the other two angles) with the
        /// game's turn clip while the Ptr already holds `to`. False when none is played (no turn controller, a pose or
        /// combat clip is busy): the caller then rotates the object at once. Main thread.
        virtual bool startNeutralActorTurn(
            const MWWorld::Ptr& /*ptr*/, const ESM::Position& /*base*/, float /*from*/, float /*to*/)
        {
            return false;
        }
        /// Task 0454: ends a turn the drawn body of `ptr` is in (the clip stops; the caller sets the heading). A no-op
        /// for anything else. Main thread.
        virtual void cancelNeutralActorTurn(const MWWorld::Ptr& /*ptr*/) {}

        /// Task 0170 (combat): plays the named clip ONCE on a drawn neutral actor, over the idle, and holds its last
        /// pose until it is stopped; an empty name stops it (the idle shows again). Does nothing without a pose
        /// controller.
        virtual void playNeutralActorClip(const MWWorld::Ptr& /*ptr*/, std::string_view /*clip*/, bool /*perSex*/) {}

        /// Task 0178 (the bow's draw speed): the clip the actor plays now runs at `multiplier` times its speed. Applied
        /// after playNeutralActorClip (a new clip starts at speed 1). The default does nothing.
        virtual void setNeutralActorClipSpeed(const MWWorld::Ptr& /*ptr*/, float /*multiplier*/) {}

        /// Task 0170: the meta of the clip playNeutralActorClip started and how far its sampling has got (empty for an
        /// actor with no such clip).
        virtual HavokPack::ClipProgress neutralActorClipProgress(const MWWorld::Ptr& /*ptr*/) { return {}; }
        /// Task 0183: the same, but waits up to `waitMilliseconds` for the meta (only repeatable test runs use it: it
        /// blocks the main thread). The default does not wait.
        virtual HavokPack::ClipProgress neutralActorClipProgressWaiting(
            const MWWorld::Ptr& ptr, int /*waitMilliseconds*/)
        {
            return neutralActorClipProgress(ptr);
        }

        /// Task 0171 stage S5-3b: the sidecar meta of a character clip for a swing that has no actor (the player's: no
        /// first-person arms). Null until the clip and the sidecars have been read on a worker; the first call for a
        /// clip starts the read. Main thread.
        virtual std::shared_ptr<const HavokPack::ClipMeta> neutralClipMeta(std::string_view /*clip*/, bool /*perSex*/)
        {
            return {};
        }

        /// Task 0267: what a paired clip ("~1/<path>", "~2/<path>") holds, read on a worker; the first ask starts the
        /// read. Main thread. The default has no paired clips.
        virtual openeden::sdk::game::PairedStatus neutralPairedClipInfo(
            std::string_view /*clip*/, openeden::sdk::game::PairedClipInfo& out)
        {
            out = {};
            return openeden::sdk::game::PairedStatus::Failed;
        }

        // Task 0174 (S5-5, death ragdolls). All main thread. The defaults do nothing, so an implementation with no
        // neutral actors needs no change.
        /// The actor's mapped bones now against their rest, as the start pose of its ragdoll. False for an actor with
        /// no ragdoll controller (a creature, the setting off) or no pelvis.
        virtual bool neutralRagdollStartPose(const MWWorld::Ptr& /*ptr*/, MWPhysics::ActorStartPose& /*out*/)
        {
            return false;
        }
        /// Starts drawing the actor's skeleton from its ragdoll (`names`: the rig bone of each state). False with a
        /// reason when the driver is refused; the actor then keeps its pose.
        virtual bool beginNeutralRagdoll(const MWWorld::Ptr& /*ptr*/, std::span<const std::string> /*names*/,
            std::span<const MWPhysics::RagdollBoneState> /*initial*/, std::string& /*reason*/)
        {
            return false;
        }
        /// The ragdoll's bodies for this frame.
        virtual void setNeutralRagdollStates(
            const MWWorld::Ptr& /*ptr*/, std::span<const MWPhysics::RagdollBoneState> /*states*/)
        {
        }
        /// Stops drawing from the ragdoll (the ragdoll is gone).
        virtual void endNeutralRagdoll(const MWWorld::Ptr& /*ptr*/) {}
        /// Task 0263: draws a corpse in a saved pose (world rotations and the pelvis' world position, in the order of
        /// `names`), with no ragdoll. False with a reason when the actor has no ragdoll controller or the driver is
        /// refused; the caller then falls back to the ragdoll.
        virtual bool beginNeutralRagdollFrozen(const MWWorld::Ptr& /*ptr*/, std::span<const std::string> /*names*/,
            std::span<const MWPhysics::RagdollBoneState> /*states*/, std::string& /*reason*/)
        {
            return false;
        }
        /// Task 0263: the pose the actor's ragdoll driver drew last (the saved form). False when no driver has drawn.
        virtual bool neutralRagdollDrivenPose(const MWWorld::Ptr& /*ptr*/, std::vector<std::string>& /*names*/,
            std::vector<MWPhysics::RagdollBoneState>& /*states*/)
        {
            return false;
        }

        // Task 0232 (door and chest sequences). Main thread. The defaults do nothing / say no.
        /// Whether the object's model plays an Open sequence (only with [Game] neutral object animations).
        virtual bool neutralObjectHasSequence(const MWWorld::Ptr& /*ptr*/) { return false; }
        /// Shows a door `progress` open (0..1); closing uses the Close sequence when the model has one.
        virtual void setNeutralObjectOpen(const MWWorld::Ptr& /*ptr*/, float /*progress*/, bool /*closing*/) {}
        /// A lid opens or closes by itself over the sequence's own time.
        virtual void setNeutralObjectTarget(const MWWorld::Ptr& /*ptr*/, bool /*open*/) {}
    };
}

#endif
