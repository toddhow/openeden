#include "shaderwarmup.hpp"

#include "shaderpermutation.hpp"

#include <algorithm>
#include <exception>
#include <sstream>
#include <tuple>

namespace vsgUtil
{
    namespace
    {
        constexpr std::size_t maxWarmupLines = 65536;

        bool endsWith(std::string_view text, std::string_view suffix)
        {
            return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
        }
    }

    WarmupList parseWarmupList(std::string_view text)
    {
        WarmupList list;
        std::set<std::pair<std::string, std::string>> seen;
        std::size_t lineNumber = 0;
        std::size_t start = 0;
        while (start <= text.size() && lineNumber < maxWarmupLines)
        {
            std::size_t end = text.find('\n', start);
            if (end == std::string_view::npos)
                end = text.size();
            std::string_view line = text.substr(start, end - start);
            start = end + 1;
            ++lineNumber;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty() || line.front() == '#')
                continue;
            const std::size_t tab = line.find('\t');
            if (tab == std::string_view::npos)
            {
                list.mErrors.push_back("line " + std::to_string(lineNumber) + ": no tab between stage and defines");
                continue;
            }
            const std::string path(line.substr(0, tab));
            std::string defines(line.substr(tab + 1));
            // The trace has more columns on its "/pipeline" lines, which name no stage.
            if (defines.find('\t') != std::string::npos || endsWith(path, "/pipeline"))
                continue;
            if (!endsWith(path, ".vert") && !endsWith(path, ".frag") && !endsWith(path, ".comp"))
            {
                list.mErrors.push_back("line " + std::to_string(lineNumber) + ": \"" + path + "\" is not a stage file");
                continue;
            }
            WarmupEntry entry;
            entry.mPath = path;
            bool good = true;
            if (defines != "-")
            {
                std::istringstream names(defines);
                for (std::string name; names >> name;)
                    entry.mDefines.insert(name);
            }
            try
            {
                defines = canonicalDefines(entry.mDefines); // refuses a name that is not an identifier
            }
            catch (const std::exception&)
            {
                good = false;
                list.mErrors.push_back(
                    "line " + std::to_string(lineNumber) + ": not a define name in \"" + defines + "\"");
            }
            if (good && seen.emplace(path, defines).second)
                list.mEntries.push_back(std::move(entry));
        }
        return list;
    }

    WarmupResult warmShaders(const WarmupList& list, const vsg::ref_ptr<const vsg::Options>& options,
        const std::function<void(const std::string&)>& log)
    {
        WarmupResult result;
        const auto begin = std::chrono::steady_clock::now();
        for (const WarmupEntry& entry : list.mEntries)
        {
            // Without the compile flag a prebuilt set answers and an unlisted one is only marked as such.
            if (findSlangPermutation(entry.mPath, entry.mDefines, options, false))
            {
                ++result.mPrebuilt;
                continue;
            }
            const auto one = std::chrono::steady_clock::now();
            const auto module = findSlangPermutation(entry.mPath, entry.mDefines, options, true);
            const auto ms
                = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - one);
            if (module)
                ++result.mReady;
            else
                ++result.mFailed;
            if (log)
            {
                std::string text = entry.mPath + " [" + canonicalDefines(entry.mDefines) + "] ";
                text += module ? "ready in " : "FAILED after ";
                log(text + std::to_string(ms.count()) + " ms");
            }
        }
        result.mElapsed
            = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin);
        return result;
    }
}
