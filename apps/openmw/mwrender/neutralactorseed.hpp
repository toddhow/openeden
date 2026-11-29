#ifndef OPENMW_MWRENDER_NEUTRALACTORSEED_H
#define OPENMW_MWRENDER_NEUTRALACTORSEED_H

// Task 0429: the number an actor's idle phase and idle fidget are drawn from. A Skyrim actor's cell ref id is its BASE
// id
// (`skyrimse:b864594`), so a seed from the id alone gave every placement of one base the same idle phase, the same
// variant and the same schedule (a row of guards of one base moved as one). The placement number (RefNum index, stable
// across visits) makes each placement its own. Pure; standard library only.

#include <cstdint>
#include <functional>
#include <string_view>

namespace MWRender
{
    inline std::uint64_t neutralActorSeed(std::string_view baseId, std::uint32_t placement)
    {
        const std::uint64_t base = static_cast<std::uint64_t>(std::hash<std::string_view>{}(baseId));
        return base ^ (static_cast<std::uint64_t>(placement) * 0x9E3779B97F4A7C15ull);
    }
}

#endif
