#ifndef OPENEDEN_COMPONENTS_HAVOKPACK_TALKGESTURE_H
#define OPENEDEN_COMPONENTS_HAVOKPACK_TALKGESTURE_H

// Task 0452: the body gestures a Skyrim person makes while it speaks. The game raises a dialogue idle event when a
// response starts and its behaviour graph plays one clip of the event's set. The sets are in
// meshes/animationsetdata/default<male|female>data/ (a clip is named by a hash there; the names below are the ones the
// hash matched, task 0452 survey):
//   IdleDialogueStart / IdleDialogueExpressiveStart: dialogueneutralexpressive a..n (14 clips, one per sex folder)
//   IdleDialogueAngryStart: dialogueangryb, dialogueangrye (per sex), dialogueresponsenegativec/d (shared)
//   IdleDialogueHappyStart: dialogueresponsepositivec/d (shared)
// Which set a response plays follows its emotion (TRDT, 0 neutral, 1 anger, 2 disgust, 3 fear, 4 sad, 5 happy,
// 6 surprise, 7 puzzled); the mapping used here (anger and disgust angry, happy happy, the rest neutral) is
// RECALLED-VERIFY. The clip inside a set is a seeded pick (the game picks at random).
//
// Pure and deterministic: no clock, no random numbers. Standard library only; any thread.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace HavokPack::TalkGesture
{
    enum class Mood
    {
        Neutral,
        Angry,
        Happy,
    };

    /// The set a response of this emotion (TRDT value) plays; an unknown value is neutral.
    [[nodiscard]] Mood moodOf(std::uint32_t emotion);

    /// A clip: `mName` has no extension; `mShared` says the file is in the animations folder itself (otherwise in the
    /// male or female sub-folder). The view points at static storage (or at the string passed to `fromEncoded`).
    struct Choice
    {
        std::string_view mName;
        bool mShared = false;
        [[nodiscard]] bool valid() const { return !mName.empty(); }
    };

    /// The seeded pick inside the mood's set; always valid.
    [[nodiscard]] Choice choose(Mood mood, std::uint64_t seed);

    /// A clip named by the pack (SDK DialogueTurn::gesture): "<name>" is in the sex folder, "/<name>" in the shared
    /// folder. The name must be 1 to 64 characters of a-z, 0-9, '_' and ' ' (a clip name never leaves the animations
    /// folder); anything else gives an invalid Choice. The result views `encoded`.
    [[nodiscard]] Choice fromEncoded(std::string_view encoded);

    inline constexpr std::size_t kNeutralCount = 14;

    /// The weight of a gesture `elapsed` seconds after it started, for a clip `duration` seconds long: a rise over
    /// `ramp`, a hold and a fall over `ramp` before the end. 0 before the start and from the end on (or for bad input).
    [[nodiscard]] float weight(float elapsed, float duration, float ramp = 0.3f);

    /// The longest a gesture plays whatever the clip's length (a clip of the game's sets lasts up to about 20 s: a
    /// gesture is cut with the same fall).
    inline constexpr float kMaxSeconds = 8.f;

    /// The least time between the starts of two gestures of one person (a conversation turn of several voice files, or
    /// a quick run of lines, is not one long wave).
    inline constexpr float kGapSeconds = 3.f;
}

#endif
