#include "colourlut.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>

namespace Render::ColourLut
{
    namespace
    {
        constexpr bool isSpace(char c)
        {
            return c == ' ' || c == '\t' || c == '\r';
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() && isSpace(text.front()))
                text.remove_prefix(1);
            while (!text.empty() && isSpace(text.back()))
                text.remove_suffix(1);
            return text;
        }

        // The next whitespace separated word of `rest`, which is advanced past it.
        std::string_view nextWord(std::string_view& rest)
        {
            rest = trim(rest);
            std::size_t end = 0;
            while (end < rest.size() && !isSpace(rest[end]))
                ++end;
            const std::string_view word = rest.substr(0, end);
            rest.remove_prefix(end);
            return word;
        }

        // A plain decimal number, finite: from_chars takes no "0x", no "nan", no "inf" and rejects a value out of
        // range (1e999) as an error.
        bool parseFloat(std::string_view word, float& value)
        {
            if (word.empty())
                return false;
            if (word.front() == '+')
                word.remove_prefix(1);
            float parsed = 0.f;
            const auto [end, code] = std::from_chars(word.data(), word.data() + word.size(), parsed);
            if (code != std::errc() || end != word.data() + word.size() || !std::isfinite(parsed))
                return false;
            value = parsed;
            return true;
        }

        bool parseInt(std::string_view word, long long& value)
        {
            if (word.empty())
                return false;
            long long parsed = 0;
            const auto [end, code] = std::from_chars(word.data(), word.data() + word.size(), parsed);
            if (code != std::errc() || end != word.data() + word.size())
                return false;
            value = parsed;
            return true;
        }

        bool fail(ParseError& error, std::size_t line, std::string message)
        {
            error.line = line;
            error.message = std::move(message);
            return false;
        }

        // DOMAIN_MIN or DOMAIN_MAX: three numbers that must be the default 0 0 0 or 1 1 1.
        bool checkDomain(std::string_view rest, float expected, ParseError& error, std::size_t line, const char* name)
        {
            for (int i = 0; i < 3; ++i)
            {
                float v = 0.f;
                if (!parseFloat(nextWord(rest), v))
                    return fail(error, line, std::string(name) + " needs three numbers");
                if (v != expected)
                    return fail(error, line,
                        std::string(name) + " other than " + (expected == 0.f ? "0 0 0" : "1 1 1")
                            + " is not supported");
            }
            if (!trim(rest).empty())
                return fail(error, line, std::string(name) + " has more than three numbers");
            return true;
        }
    }

    bool Table::valid() const
    {
        if (size < minSize || size > maxSize)
            return false;
        const std::size_t count = static_cast<std::size_t>(size) * size * size * 3;
        return rgb.size() == count;
    }

    std::string ParseError::describe(std::string_view name) const
    {
        std::string text(name);
        if (line != 0)
            text += ":" + std::to_string(line);
        return text + ": " + message;
    }

    std::optional<Table> parseCube(std::string_view text, ParseError& error)
    {
        error = ParseError{};
        if (text.size() > maxTextBytes)
        {
            fail(error, 0, "the file is larger than " + std::to_string(maxTextBytes) + " bytes");
            return std::nullopt;
        }
        Table table;
        std::size_t entries = 0;
        std::size_t expected = 0;
        std::size_t lineNumber = 0;
        bool haveSize = false;
        while (!text.empty())
        {
            ++lineNumber;
            const std::size_t newline = text.find('\n');
            std::string_view line = text.substr(0, newline);
            text.remove_prefix(newline == std::string_view::npos ? text.size() : newline + 1);
            if (line.size() > maxLineBytes)
            {
                fail(error, lineNumber, "the line is longer than " + std::to_string(maxLineBytes) + " bytes");
                return std::nullopt;
            }
            if (line.find('\0') != std::string_view::npos)
            {
                fail(error, lineNumber, "the line holds a zero byte (this is not a text file)");
                return std::nullopt;
            }
            line = trim(line);
            if (line.empty() || line.front() == '#')
                continue;
            const bool data = (line.front() >= '0' && line.front() <= '9') || line.front() == '-' || line.front() == '+'
                || line.front() == '.';
            if (!data)
            {
                std::string_view rest = line;
                const std::string_view keyword = nextWord(rest);
                if (keyword == "TITLE")
                {
                    rest = trim(rest);
                    if (rest.size() >= 2 && rest.front() == '"' && rest.back() == '"')
                        rest = rest.substr(1, rest.size() - 2);
                    table.title = std::string(rest);
                }
                else if (keyword == "LUT_3D_SIZE")
                {
                    long long size = 0;
                    if (haveSize)
                        return fail(error, lineNumber, "LUT_3D_SIZE is given twice"), std::nullopt;
                    if (!parseInt(nextWord(rest), size) || !trim(rest).empty())
                        return fail(error, lineNumber, "LUT_3D_SIZE needs one whole number"), std::nullopt;
                    if (size < minSize || size > maxSize)
                        return fail(error, lineNumber,
                                   "LUT_3D_SIZE " + std::to_string(size) + " is outside " + std::to_string(minSize)
                                       + " to " + std::to_string(maxSize)),
                               std::nullopt;
                    table.size = static_cast<int>(size);
                    expected = static_cast<std::size_t>(size) * size * size;
                    table.rgb.reserve(expected * 3);
                    haveSize = true;
                }
                else if (keyword == "LUT_1D_SIZE")
                    return fail(error, lineNumber, "a 1D table (LUT_1D_SIZE) is not supported, only LUT_3D_SIZE"),
                           std::nullopt;
                else if (keyword == "DOMAIN_MIN")
                {
                    if (!checkDomain(rest, 0.f, error, lineNumber, "DOMAIN_MIN"))
                        return std::nullopt;
                }
                else if (keyword == "DOMAIN_MAX")
                {
                    if (!checkDomain(rest, 1.f, error, lineNumber, "DOMAIN_MAX"))
                        return std::nullopt;
                }
                else
                    return fail(error, lineNumber, "unknown keyword '" + std::string(keyword.substr(0, 32)) + "'"),
                           std::nullopt;
                continue;
            }
            if (!haveSize)
                return fail(error, lineNumber, "a data line comes before LUT_3D_SIZE"), std::nullopt;
            if (entries >= expected)
                return fail(error, lineNumber, "more entries than LUT_3D_SIZE says (" + std::to_string(expected) + ")"),
                       std::nullopt;
            std::string_view rest = line;
            float v[3];
            for (float& component : v)
            {
                if (!parseFloat(nextWord(rest), component))
                    return fail(error, lineNumber, "an entry needs three finite decimal numbers"), std::nullopt;
            }
            if (!trim(rest).empty())
                return fail(error, lineNumber, "an entry has more than three numbers"), std::nullopt;
            for (float component : v)
                table.rgb.push_back(std::clamp(component, 0.f, 1.f));
            ++entries;
        }
        if (!haveSize)
            return fail(error, 0, "there is no LUT_3D_SIZE"), std::nullopt;
        if (entries != expected)
            return fail(error, lineNumber,
                       "the file has " + std::to_string(entries) + " entries, LUT_3D_SIZE says "
                           + std::to_string(expected)),
                   std::nullopt;
        return table;
    }

    Table identity(int size)
    {
        Table table;
        if (size < minSize || size > maxSize)
            return table;
        table.size = size;
        table.title = "identity";
        table.rgb.reserve(static_cast<std::size_t>(size) * size * size * 3);
        const float scale = 1.f / static_cast<float>(size - 1);
        for (int b = 0; b < size; ++b)
            for (int g = 0; g < size; ++g)
                for (int r = 0; r < size; ++r)
                {
                    table.rgb.push_back(static_cast<float>(r) * scale);
                    table.rgb.push_back(static_cast<float>(g) * scale);
                    table.rgb.push_back(static_cast<float>(b) * scale);
                }
        return table;
    }

    Table blendWithIdentity(const Table& table, float strength)
    {
        if (!table.valid())
            return table;
        const float s = std::isnan(strength) ? 0.f : std::clamp(strength, 0.f, 1.f);
        Table out = identity(table.size);
        out.title = table.title;
        if (s == 0.f)
            return out;
        if (s == 1.f)
            return table;
        for (std::size_t i = 0; i < out.rgb.size(); ++i)
            out.rgb[i] += (table.rgb[i] - out.rgb[i]) * s;
        return out;
    }

    float textureCoordinate(float colour, int size)
    {
        const float n = static_cast<float>(std::max(size, 1));
        const float c = std::isnan(colour) ? 0.f : std::clamp(colour, 0.f, 1.f);
        return c * ((n - 1.f) / n) + 0.5f / n;
    }

    std::array<float, 3> sample(const Table& table, const std::array<float, 3>& colour)
    {
        if (!table.valid())
            return { 0.f, 0.f, 0.f };
        const int n = table.size;
        // The position in entries: the texture coordinate times n, less the half texel (the shader's sampler does the
        // same arithmetic); clamp to edge.
        float position[3];
        int low[3];
        float fraction[3];
        for (int i = 0; i < 3; ++i)
        {
            const float coordinate = textureCoordinate(colour[i], n);
            position[i] = std::clamp(coordinate * static_cast<float>(n) - 0.5f, 0.f, static_cast<float>(n - 1));
            low[i] = std::min(static_cast<int>(position[i]), n - 1);
            fraction[i] = position[i] - static_cast<float>(low[i]);
        }
        std::array<float, 3> out{ 0.f, 0.f, 0.f };
        for (int corner = 0; corner < 8; ++corner)
        {
            const int dr = corner & 1;
            const int dg = (corner >> 1) & 1;
            const int db = (corner >> 2) & 1;
            const float weight = (dr ? fraction[0] : 1.f - fraction[0]) * (dg ? fraction[1] : 1.f - fraction[1])
                * (db ? fraction[2] : 1.f - fraction[2]);
            if (weight == 0.f)
                continue;
            const int r = std::min(low[0] + dr, n - 1);
            const int g = std::min(low[1] + dg, n - 1);
            const int b = std::min(low[2] + db, n - 1);
            const std::size_t at = (static_cast<std::size_t>(b) * n + g) * n + r;
            for (int c = 0; c < 3; ++c)
                out[c] += weight * table.rgb[at * 3 + c];
        }
        return out;
    }

    std::uint16_t floatToHalf(float value)
    {
        if (std::isnan(value))
            return 0;
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        const std::uint16_t sign = static_cast<std::uint16_t>((bits >> 16) & 0x8000u);
        const float magnitude = std::fabs(value);
        if (magnitude >= 65520.f)
            return static_cast<std::uint16_t>(sign | 0x7bffu);
        std::uint32_t abs;
        std::memcpy(&abs, &magnitude, sizeof(abs));
        const int exponent = static_cast<int>(abs >> 23) - 127 + 15;
        if (exponent <= 0)
        {
            // A subnormal half or zero, in units of 2^-24.
            const long units = std::lround(magnitude * 16777216.f);
            return static_cast<std::uint16_t>(sign | std::min(units, 0x400l));
        }
        std::uint32_t half = (static_cast<std::uint32_t>(exponent) << 10) | ((abs & 0x7fffffu) >> 13);
        const std::uint32_t rest = abs & 0x1fffu;
        if (rest > 0x1000u || (rest == 0x1000u && (half & 1u)))
            ++half;
        return static_cast<std::uint16_t>(sign | std::min(half, 0x7bffu));
    }

    float halfToFloat(std::uint16_t half)
    {
        const float sign = (half & 0x8000u) ? -1.f : 1.f;
        const int exponent = (half >> 10) & 0x1f;
        const int mantissa = half & 0x3ff;
        if (exponent == 0)
            return sign * std::ldexp(static_cast<float>(mantissa), -24);
        if (exponent == 31)
            return sign * 65504.f; // no infinities or NaNs come out of floatToHalf
        return sign * std::ldexp(static_cast<float>(mantissa | 0x400), exponent - 25);
    }

    std::vector<std::uint16_t> toHalfRgba(const Table& table)
    {
        std::vector<std::uint16_t> words;
        if (!table.valid())
            return words;
        const std::size_t count = table.rgb.size() / 3;
        words.reserve(count * 4);
        for (std::size_t i = 0; i < count; ++i)
        {
            words.push_back(floatToHalf(table.rgb[i * 3 + 0]));
            words.push_back(floatToHalf(table.rgb[i * 3 + 1]));
            words.push_back(floatToHalf(table.rgb[i * 3 + 2]));
            words.push_back(floatToHalf(1.f));
        }
        return words;
    }
}
