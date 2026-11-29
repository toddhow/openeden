#ifndef OPENEDEN_GAME_SKYRIMSE_TALK_GESTURE_H
#define OPENEDEN_GAME_SKYRIMSE_TALK_GESTURE_H

// Task 0452: the body gesture a response's SPEAKER IDLE (INFO SNAM -> IDLE record -> its ENAM behaviour event) stands
// for. The game raises the event and its behaviour graph plays one clip of the event's set
// (meshes/animationsetdata/default<male|female>data/<event>.txt; the clips are named there by a hash, and the names
// below are the ones that hash matched in the five masters). Only gestures that need no prop and no furniture are
// listed: a lute, a cooking pot, a book, a quill or a bow in the hand cannot be shown without the object (those
// events are left to the seeded fallback, task 0452). An entry is "<name>" for a clip in the male/female folder and
// "/<name>" for one in the shared animations folder (the encoding of SDK DialogueTurn::gesture).
// Pure, standard library only.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace game_skyrimse::talkgesture
{
    struct EventClips
    {
        std::string_view mEvent; // lower case
        std::array<std::string_view, 4> mClips; // unused entries are empty
    };

    inline constexpr std::array<EventClips, 21> kEvents = { {
        { "idlepointclose", { "/mt_pointclose", "", "", "" } },
        { "idlepointfar_01", { "/mt_pointfar_01", "", "", "" } },
        { "idlepointfar_02", { "/mt_pointfar_02", "", "", "" } },
        { "idlegive", { "/idlegive", "", "", "" } },
        { "idlesell", { "/idlesell", "", "", "" } },
        { "idlecivilwarcheer", { "/special_civilwarcheer", "", "", "" } },
        { "idlesalute", { "/idlesalute", "", "", "" } },
        { "idlecomethisway", { "/special_waveover", "", "", "" } },
        { "idlewave", { "/idlewave", "", "", "" } },
        { "idlelaugh", { "/idlelaugh", "", "", "" } },
        { "idlewipebrow", { "/idlewipebrow", "", "", "" } },
        { "idlesurrender", { "/special_surrender", "", "", "" } },
        { "idlenervous",
            { "/mt_idle_nervous", "/mt_idle_nervous_lookaround", "/mt_idle_nervous_lookleft",
                "/mt_idle_nervous_lookright" } },
        { "idledialoguemovingtalka", { "dialoguemovingtalka", "", "", "" } },
        { "idledialoguemovingtalkb", { "dialoguemovingtalkb", "", "", "" } },
        { "idledialoguemovingtalkc", { "dialoguemovingtalkc", "", "", "" } },
        { "idledialoguemovingtalkd", { "dialoguemovingtalkd", "", "", "" } },
        { "loosedialogueresponsenegative",
            { "/dialogueangryb", "dialogueangrye", "/dialogueresponsenegativec", "/dialogueresponsenegatived" } },
        { "loosedialogueresponsepositive", { "/dialogueresponsepositivec", "/dialogueresponsepositived", "", "" } },
        { "idledialoguestart",
            { "dialogueneutralexpressivea", "dialogueneutralexpressiveb", "dialogueneutralexpressivec",
                "dialogueneutralexpressived" } },
        { "idledialogueexpressivestart",
            { "dialogueneutralexpressivee", "dialogueneutralexpressivef", "dialogueneutralexpressiveg",
                "dialogueneutralexpressiveh" } },
    } };

    /// The gesture clip (encoded as above) for an IDLE record's event, seeded pick among the event's clips; empty when
    /// the event is not one of the prop-free gestures. `event` may have any case.
    [[nodiscard]] inline std::string gestureForEvent(std::string_view event, std::uint64_t seed)
    {
        std::string lower(event);
        for (char& c : lower)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        for (const EventClips& e : kEvents)
        {
            if (e.mEvent != lower)
                continue;
            std::size_t count = 0;
            while (count < e.mClips.size() && !e.mClips[count].empty())
                ++count;
            if (count == 0)
                return {};
            std::uint64_t z = seed + 0x9E3779B97F4A7C15ull;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            z ^= z >> 31;
            return std::string(e.mClips[(z >> 20) % count]);
        }
        return {};
    }
}

#endif
