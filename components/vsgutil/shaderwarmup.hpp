#ifndef OPENEDEN_VSGUTIL_SHADERWARMUP_H
#define OPENEDEN_VSGUTIL_SHADERWARMUP_H

#include <chrono>
#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <vsg/core/ref_ptr.h>
#include <vsg/io/Options.h>

namespace vsgUtil
{
    /*
     * Task 0379: the shader warm-up list. A shader set that is not prebuilt is compiled at run time and WAITED for
     * (task 0363), so a frame in play can be held for 0.3 to 2.5 s. A warm-up list names the (stage, define set) pairs
     * a profile needs; `openmw --warm-shaders <file>` compiles every one that is not prebuilt into the shader cache
     * (tools/testprofile/prepare.sh does it), so the same sets read back from the cache in milliseconds during play.
     *
     * The text is the one OPENEDEN_SHADER_TRACE writes: one "<stage file><TAB><canonical defines or ->" per line, for
     * example "default/main.frag<TAB>COLOR NORMAL TEXCOORD UVSETS_1 VERTEX". Lines starting with '#' and empty lines
     * are skipped, and so are the trace's "<family>/pipeline" lines (they name no stage).
     */
    struct WarmupEntry
    {
        std::string mPath;
        std::set<std::string> mDefines;
    };

    struct WarmupList
    {
        std::vector<WarmupEntry> mEntries;
        /// One text per line that could not be read ("line N: why"); the line is skipped.
        std::vector<std::string> mErrors;
    };

    /// Reads a warm-up list (the entries come in file order, a pair that appears twice once). At most 65,536 lines.
    WarmupList parseWarmupList(std::string_view text);

    struct WarmupResult
    {
        std::size_t mPrebuilt = 0; ///< sets the build lists: nothing to do
        std::size_t mReady = 0; ///< sets compiled now or read back from the cache
        std::size_t mFailed = 0; ///< sets the runtime refused or could not compile
        std::chrono::milliseconds mElapsed{ 0 };
    };

    /// Asks `options` (the game's shader options, with the SlangRuntime) for every entry and waits for it. The
    /// compiles run one after another on the runtime's worker; the calling thread waits (and pumps, if the runtime
    /// has a pump). `log` gets one line per set that was compiled or failed (may be empty).
    WarmupResult warmShaders(const WarmupList& list, const vsg::ref_ptr<const vsg::Options>& options,
        const std::function<void(const std::string&)>& log = {});
}

#endif
