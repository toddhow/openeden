#ifndef OPENEDEN_COMPONENTS_HAVOKPACK_SEATGESTURE_H
#define OPENEDEN_COMPONENTS_HAVOKPACK_SEATGESTURE_H

// Task 0457: a seated Skyrim person gestures while it speaks. The archive has NO seated dialogue clips (survey, task
// 0457: the only chair "dialogue" clips are five of one DLC01 character's, chair_snowelfprincedialogue a..e), so the
// standing gesture clips of task 0452 are laid over the seat pose on the UPPER BODY only: spine, neck, head, clavicles,
// arms, hands and fingers. Pelvis, centre of mass, legs and everything else keep the seat clip.
//
// A standing clip's rotations are not a seated body's rotations, so the clip is not blended in absolute. Each bone
// takes the CHANGE of the gesture since its first frame (the person's calm standing pose), composed on the seat pose:
//     result = seat * inverse(gestureAtStart) * gestureNow
// scaled by a strength (a look: OURS) and the gesture's rise and fall weight. Translations are left to the seat clip.
//
// Pure and deterministic. Standard library only; any thread. Formats layer.

#include "skeleton.hpp"

#include <algorithm>
#include <string_view>

namespace HavokPack::SeatGesture
{
    /// How much of the gesture's change a seated person shows (OURS; 1 would be the standing amplitude, which lifts a
    /// hand through a table top or into a lap; chosen by frames, task 0457).
    inline constexpr float kStrength = 1.0f;

    /// Whether the bone belongs to the upper body: its lower-case name (the clip track bone, for example
    /// "npc l upperarm [lua ]") contains spine, neck, head, clavicle, upperarm, forearm, hand, finger or thumb and none
    /// of weapon, shield, magic, camera or target (attachment nodes).
    [[nodiscard]] bool isUpperBodyBone(std::string_view lowerName);

    /// Whether a seat clip may have a gesture laid over it: the chair, bar stool and table idles (not a lean on a
    /// counter, where the hands are on the wood, and not a transition clip).
    [[nodiscard]] bool allowsGesture(std::string_view seatClip);

    /// The seat pose with the gesture's change since `gestureStart` composed on it, `weight` (0..1, times kStrength)
    /// of the way. The translation and scale are the seat's. A weight of 0 (or less, or not a number) gives the seat
    /// rotation unchanged.
    [[nodiscard]] Transform overlay(
        const Transform& seat, const Transform& gestureNow, const Transform& gestureStart, float weight);
}

#endif
