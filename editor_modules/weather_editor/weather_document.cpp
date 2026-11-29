#include "weather_document.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <system_error>

namespace weather_editor
{
    using namespace openeden::editor;

    namespace
    {
        constexpr double kStripStartX = 0.0; // metres: the strips run from hour 0 to hour 24
        constexpr double kMetresPerHour = 1.0;
        constexpr double kStripHeight = 1.0;
        constexpr double kStripPitch = 1.5;

        std::string shortestText(float value)
        {
            char buffer[48];
            const auto result = std::to_chars(buffer, buffer + sizeof(buffer) - 1, value);
            return std::string(buffer, result.ptr);
        }

        std::string lowerKind(ColourKind kind)
        {
            std::string out = colourKindName(kind);
            for (char& c : out)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return out;
        }

        const char* const kChannel[3] = { "r", "g", "b" };

        float& channelOf(WeatherColour& c, int i)
        {
            return i == 0 ? c.r : (i == 1 ? c.g : c.b);
        }

        WeatherColour& colourSlot(Preset& p, ColourKind kind, TimeOfDay time)
        {
            PerTimeOfDay<WeatherColour>& t = p.colours[kind];
            return time == Sunrise ? t.sunrise : (time == Day ? t.day : (time == Sunset ? t.sunset : t.night));
        }

        float& fogSlot(Preset& p, TimeOfDay time)
        {
            return time == Sunrise
                ? p.fogDepth.sunrise
                : (time == Day ? p.fogDepth.day : (time == Sunset ? p.fogDepth.sunset : p.fogDepth.night));
        }

        float& transitionSlot(Preset& p, ColourKind kind, int which)
        {
            Transition& t = p.windows.kinds[kind];
            return which == 0 ? t.preSunrise : (which == 1 ? t.postSunrise : (which == 2 ? t.preSunset : t.postSunset));
        }

        struct Field
        {
            PropertyDesc desc;
            std::function<PropertyValue(const Preset&, double hour)> get;
            std::function<bool(Preset&, const PropertyValue&)> set; // empty: read only
        };

        bool finiteIn(const PropertyValue& v, double lo, double hi, double& out)
        {
            const double* d = std::get_if<double>(&v);
            if (d == nullptr || !std::isfinite(*d) || *d < lo || *d > hi)
                return false;
            out = *d;
            return true;
        }

        Field floatField(const std::string& id, const std::string& label, const std::string& group, double lo,
            double hi, double step, const std::string& unit, std::function<float&(Preset&)> slot)
        {
            Field f;
            f.desc.id = id;
            f.desc.label = label;
            f.desc.group = group;
            f.desc.type = PropertyType::Float;
            f.desc.min = lo;
            f.desc.max = hi;
            f.desc.step = step;
            f.desc.unit = unit;
            f.get = [slot](const Preset& p, double) {
                // The slot function wants a mutable preset; reading through it never changes anything.
                return PropertyValue(static_cast<double>(slot(const_cast<Preset&>(p))));
            };
            f.set = [slot, lo, hi](Preset& p, const PropertyValue& v) {
                double d = 0;
                if (!finiteIn(v, lo, hi, d))
                    return false;
                slot(p) = static_cast<float>(d);
                return true;
            };
            return f;
        }

        Field readOnlyText(const std::string& id, const std::string& label, const std::string& group,
            std::function<std::string(const Preset&, double)> text)
        {
            Field f;
            f.desc.id = id;
            f.desc.label = label;
            f.desc.group = group;
            f.desc.type = PropertyType::String;
            f.desc.readOnly = true;
            f.get = [text](const Preset& p, double hour) { return PropertyValue(text(p, hour)); };
            return f;
        }

        Field readOnlyNumber(const std::string& id, const std::string& label, const std::string& group,
            std::function<double(const Preset&, double)> number)
        {
            Field f;
            f.desc.id = id;
            f.desc.label = label;
            f.desc.group = group;
            f.desc.type = PropertyType::Float;
            f.desc.readOnly = true;
            f.desc.min = 0;
            f.desc.max = 100000;
            f.get = [number](const Preset& p, double hour) { return PropertyValue(number(p, hour)); };
            return f;
        }

        std::string colourText(const WeatherColour& c)
        {
            char buffer[96];
            std::snprintf(buffer, sizeof(buffer), "%s  (%.3f, %.3f, %.3f)", hexColour(c).c_str(), c.r, c.g, c.b);
            return buffer;
        }

        std::vector<Field> buildFields()
        {
            std::vector<Field> fields;

            Field name;
            name.desc.id = "preset.name";
            name.desc.label = "Name";
            name.desc.type = PropertyType::String;
            name.desc.tooltip = "The weather's name (1 to 64 characters)";
            name.desc.group = "Weather";
            name.get = [](const Preset& p, double) { return PropertyValue(p.name); };
            name.set = [](Preset& p, const PropertyValue& v) {
                const std::string* s = std::get_if<std::string>(&v);
                if (s == nullptr || s->empty() || s->size() > 64)
                    return false;
                for (char c : *s)
                    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
                        return false;
                p.name = *s;
                return true;
            };
            fields.push_back(std::move(name));

            // The playhead: 1 second of Studio's timeline is 1 hour.
            fields.push_back(readOnlyText("now.time", "Hour of day", "At the playhead",
                [](const Preset&, double hour) { return hourText(hour); }));
            for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
            {
                const auto kind = static_cast<ColourKind>(k);
                fields.push_back(readOnlyText("now." + lowerKind(kind), std::string(colourKindName(kind)) + " colour",
                    "At the playhead", [kind](const Preset& p, double hour) {
                        return colourText(colourAtHour(p.colours[kind], static_cast<float>(hour), p.windows, kind));
                    }));
            }
            fields.push_back(
                readOnlyNumber("now.fogDepth", "Fog depth", "At the playhead", [](const Preset& p, double hour) {
                    return static_cast<double>(fogDepthAtHour(p, static_cast<float>(hour)));
                }));

            const auto derived = [](const char* id, const char* label, float Derived::*member) {
                return readOnlyNumber(std::string("derived.") + id, label, "Derived state (what the renderer is told)",
                    [member](const Preset& p, double) { return static_cast<double>(derivedState(p).*member); });
            };
            fields.push_back(derived("intensity", "Precipitation intensity", &Derived::intensity));
            fields.push_back(derived("storminess", "Storminess", &Derived::storminess));
            fields.push_back(derived("coverage", "Cloud coverage target", &Derived::cloudCoverage));
            fields.push_back(derived("darkness", "Cloud darkness target", &Derived::cloudDarkness));
            fields.push_back(derived("anvil", "Cloud anvil target", &Derived::cloudAnvil));

            const std::string wind = "Wind and clouds";
            fields.push_back(floatField(
                "wind.speed", "Wind speed", wind, 0, 4, 0.05, "", [](Preset& p) -> float& { return p.windSpeed; }));
            fields.push_back(floatField(
                "cloud.speed", "Cloud speed", wind, 0, 20, 0.05, "", [](Preset& p) -> float& { return p.cloudSpeed; }));
            fields.push_back(floatField("cloud.maxPercent", "Clouds maximum", wind, 0, 1, 0.05, "",
                [](Preset& p) -> float& { return p.cloudsMaximumPercent; }));
            fields.push_back(floatField(
                "glare.view", "Sun glare view", wind, 0, 1, 0.05, "", [](Preset& p) -> float& { return p.glareView; }));
            fields.push_back(floatField("transition.delta", "Transition speed", wind, 0, 1, 0.005, "per s",
                [](Preset& p) -> float& { return p.transitionDelta; }));

            const std::string precip = "Precipitation and thunder";
            Field kind;
            kind.desc.id = "precip.kind";
            kind.desc.label = "What falls";
            kind.desc.type = PropertyType::Choice;
            kind.desc.group = precip;
            for (int i = 0; i <= static_cast<int>(Kind::Blizzard); ++i)
                kind.desc.choices.push_back(kindName(static_cast<Kind>(i)));
            kind.get = [](const Preset& p, double) { return PropertyValue(std::string(kindName(p.kind))); };
            kind.set = [](Preset& p, const PropertyValue& v) {
                const std::string* s = std::get_if<std::string>(&v);
                return s != nullptr && parseKind(*s, p.kind);
            };
            fields.push_back(std::move(kind));
            Field drops;
            drops.desc.id = "precip.raindrops";
            drops.desc.label = "Raindrops (Max_Raindrops)";
            drops.desc.type = PropertyType::Int;
            drops.desc.tooltip = "The heaviest vanilla rain is 650";
            drops.desc.group = precip;
            drops.desc.min = 0;
            drops.desc.max = 100000;
            drops.desc.step = 10;
            drops.get
                = [](const Preset& p, double) { return PropertyValue(static_cast<std::int64_t>(p.rainMaxRaindrops)); };
            drops.set = [](Preset& p, const PropertyValue& v) {
                const std::int64_t* i = std::get_if<std::int64_t>(&v);
                if (i == nullptr || *i < 0 || *i > 100000)
                    return false;
                p.rainMaxRaindrops = static_cast<int>(*i);
                return true;
            };
            fields.push_back(std::move(drops));
            fields.push_back(floatField("precip.threshold", "Precipitation threshold", precip, 0, 1, 0.05, "",
                [](Preset& p) -> float& { return p.precipitationThreshold; }));
            fields.push_back(floatField("thunder.frequency", "Thunder frequency", precip, 0, 10, 0.05, "",
                [](Preset& p) -> float& { return p.thunderFrequency; }));
            fields.push_back(floatField("thunder.threshold", "Thunder threshold", precip, 0, 1, 0.05, "",
                [](Preset& p) -> float& { return p.thunderThreshold; }));

            for (int t = 0; t < static_cast<int>(TimeOfDayCount); ++t)
            {
                const auto time = static_cast<TimeOfDay>(t);
                fields.push_back(floatField(std::string("fogdepth.") + timeOfDayName(time),
                    std::string("Fog depth, ") + timeOfDayName(time), "Fog depth", 0, 4, 0.01, "",
                    [time](Preset& p) -> float& { return fogSlot(p, time); }));
            }

            for (int c = 0; c < 3; ++c)
                fields.push_back(floatField(std::string("sundisc.") + kChannel[c],
                    std::string("Sun disc at sunset, ") + kChannel[c], "Sun disc at sunset", 0, 1, 0.01, "",
                    [c](Preset& p) -> float& { return channelOf(p.sunDiscSunset, c); }));

            for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
                for (int t = 0; t < static_cast<int>(TimeOfDayCount); ++t)
                {
                    const auto kindEnum = static_cast<ColourKind>(k);
                    const auto time = static_cast<TimeOfDay>(t);
                    const std::string group = std::string(colourKindName(kindEnum)) + " colour, " + timeOfDayName(time);
                    for (int c = 0; c < 3; ++c)
                        fields.push_back(
                            floatField("colour." + lowerKind(kindEnum) + "." + timeOfDayName(time) + "." + kChannel[c],
                                std::string(colourKindName(kindEnum)) + " " + timeOfDayName(time) + " " + kChannel[c],
                                group, 0, 1, 0.005, "", [kindEnum, time, c](Preset& p) -> float& {
                                    return channelOf(colourSlot(p, kindEnum, time), c);
                                }));
                }

            const std::string clock = "Clock (hours)";
            fields.push_back(floatField("clock.sunriseTime", "Sunrise", clock, 0, 24, 0.25, "h",
                [](Preset& p) -> float& { return p.windows.sunriseTime; }));
            fields.push_back(floatField("clock.sunriseDuration", "Sunrise duration", clock, 0, 12, 0.25, "h",
                [](Preset& p) -> float& { return p.windows.sunriseDuration; }));
            fields.push_back(floatField("clock.sunsetTime", "Sunset", clock, 0, 24, 0.25, "h",
                [](Preset& p) -> float& { return p.windows.sunsetTime; }));
            fields.push_back(floatField("clock.sunsetDuration", "Sunset duration", clock, 0, 12, 0.25, "h",
                [](Preset& p) -> float& { return p.windows.sunsetDuration; }));
            static const char* const whichNames[4] = { "pre-sunrise", "post-sunrise", "pre-sunset", "post-sunset" };
            for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
                for (int w = 0; w < 4; ++w)
                {
                    const auto kindEnum = static_cast<ColourKind>(k);
                    fields.push_back(floatField("transition." + lowerKind(kindEnum) + "." + whichNames[w],
                        std::string(colourKindName(kindEnum)) + " " + whichNames[w], "Blend windows (hours)", 0, 12,
                        0.25, "h", [kindEnum, w](Preset& p) -> float& { return transitionSlot(p, kindEnum, w); }));
                }

            for (const LookSetting& setting : lookSettings())
            {
                Field f;
                f.desc.id = "look." + std::string(setting.key);
                f.desc.label = std::string(setting.label);
                f.desc.group = "Look settings (written as a settings fragment)";
                f.desc.tooltip = "[Rendering] " + std::string(setting.key)
                    + (setting.needs.empty() ? "" : " (needs " + std::string(setting.needs) + ")");
                const LookSetting* s = &setting; // the catalogue lives for the process
                switch (setting.type)
                {
                    case LookSetting::Type::Bool:
                        f.desc.type = PropertyType::Bool;
                        f.get = [s](const Preset& p, double) { return PropertyValue(lookValue(p, *s) == "true"); };
                        break;
                    case LookSetting::Type::Float:
                        f.desc.type = PropertyType::Float;
                        f.desc.min = setting.min;
                        f.desc.max = setting.max;
                        f.desc.step = 0.05;
                        f.get = [s](const Preset& p, double) {
                            return PropertyValue(std::strtod(lookValue(p, *s).c_str(), nullptr));
                        };
                        break;
                    case LookSetting::Type::Choice:
                        f.desc.type = PropertyType::Choice;
                        for (std::string_view choice : setting.choices)
                            f.desc.choices.emplace_back(choice);
                        f.get = [s](const Preset& p, double) { return PropertyValue(lookValue(p, *s)); };
                        break;
                }
                f.set = [s](Preset& p, const PropertyValue& v) {
                    std::string text;
                    if (s->type == LookSetting::Type::Bool)
                    {
                        const bool* b = std::get_if<bool>(&v);
                        if (b == nullptr)
                            return false;
                        text = *b ? "true" : "false";
                    }
                    else if (s->type == LookSetting::Type::Float)
                    {
                        const double* d = std::get_if<double>(&v);
                        if (d == nullptr || !std::isfinite(*d))
                            return false;
                        text = shortestText(static_cast<float>(*d));
                    }
                    else
                    {
                        const std::string* str = std::get_if<std::string>(&v);
                        if (str == nullptr)
                            return false;
                        text = *str;
                    }
                    if (!validLookValue(*s, text))
                        return false;
                    if (text == s->defaultText)
                        p.look.erase(std::string(s->key)); // the default is "not chosen": nothing to export
                    else
                        p.look[std::string(s->key)] = text;
                    return true;
                };
                fields.push_back(std::move(f));
            }
            return fields;
        }

        const std::vector<Field>& fields()
        {
            static const std::vector<Field> table = buildFields();
            return table;
        }

        const Field* findField(std::string_view id)
        {
            for (const Field& f : fields())
                if (f.desc.id == id)
                    return &f;
            return nullptr;
        }
    }

    std::string hourText(double hour)
    {
        if (!std::isfinite(hour))
            hour = 0;
        hour = std::fmod(hour, 24.0);
        if (hour < 0)
            hour += 24.0;
        int minutes = static_cast<int>(std::lround(hour * 60.0));
        if (minutes >= 24 * 60)
            minutes = 0;
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
        return buffer;
    }

    std::string hexColour(const WeatherColour& colour)
    {
        const auto byte = [](float v) {
            return static_cast<int>(std::lround(std::clamp(std::isfinite(v) ? v : 0.f, 0.f, 1.f) * 255.f));
        };
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", byte(colour.r), byte(colour.g), byte(colour.b));
        return buffer;
    }

    // ---- the document ---------------------------------------------------------------------------------------------

    class WeatherDocument::Impl
    {
    public:
        class Props final : public PropertySource
        {
        public:
            explicit Props(Impl& owner)
                : mOwner(owner)
            {
            }
            std::vector<PropertyDesc> describe() const override
            {
                std::vector<PropertyDesc> out;
                out.reserve(fields().size());
                for (const Field& f : fields())
                    out.push_back(f.desc);
                return out;
            }
            PropertyValue get(std::string_view id) const override
            {
                const Field* f = findField(id);
                return f != nullptr ? f->get(mOwner.mPreset, mOwner.hour()) : PropertyValue(false);
            }
            std::unique_ptr<Command> makeSetCommand(std::string_view id, const PropertyValue& value) override
            {
                const Field* f = findField(id);
                if (f == nullptr || !f->set)
                    return nullptr;
                Preset trial = mOwner.mPreset;
                if (!f->set(trial, value))
                    return nullptr;
                return std::make_unique<SetCommand>(
                    mOwner, std::string(id), f->get(mOwner.mPreset, 0), f->get(trial, 0));
            }

        private:
            Impl& mOwner;
        };

        class SetCommand final : public Command
        {
        public:
            SetCommand(Impl& owner, std::string id, PropertyValue before, PropertyValue after)
                : mOwner(owner)
                , mId(std::move(id))
                , mBefore(std::move(before))
                , mAfter(std::move(after))
            {
            }
            std::string_view label() const override { return "Edit weather value"; }
            void redo() override { mOwner.apply(mId, mAfter); }
            void undo() override { mOwner.apply(mId, mBefore); }
            int mergeId() const override { return static_cast<int>(std::hash<std::string>{}(mId)&0x3fffffff); }
            bool mergeWith(const Command& next) override
            {
                const auto* other = dynamic_cast<const SetCommand*>(&next);
                if (other == nullptr || other->mId != mId || &other->mOwner != &mOwner)
                    return false;
                mAfter = other->mAfter;
                return true;
            }

        private:
            Impl& mOwner;
            std::string mId;
            PropertyValue mBefore, mAfter;
        };

        class Gizmo final : public openeden::editor::Gizmo
        {
        public:
            explicit Gizmo(Impl& owner)
                : mOwner(owner)
            {
            }
            std::string_view id() const override { return "weather.strips"; }
            void draw(OverlaySink& sink) const override;

        private:
            Impl& mOwner;
        };

        class Track final : public CurveTrack
        {
        public:
            explicit Track(Impl& owner)
                : mOwner(owner)
            {
            }
            std::string_view id() const override { return "weather.colours"; }
            std::string_view title() const override { return "Colours by hour (1 s = 1 h)"; }
            std::vector<TimelineKey> keys() const override
            {
                const Windows& w = mOwner.mPreset.windows;
                const Transition& t = w.kinds[Sky];
                const double sunriseStart = w.nightEnd() - t.preSunrise;
                const double sunriseMid = sunriseStart + (w.dayStart() + t.postSunrise - sunriseStart) / 2.0;
                const double sunsetStart = w.dayEnd() - t.preSunset;
                const double sunsetMid = sunsetStart + (w.nightStart() + t.postSunset - sunsetStart) / 2.0;
                const double night = std::fmod((w.nightStart() + 24.0 + w.nightEnd()) / 2.0, 24.0);
                return { { sunriseMid, "sunrise" }, { (w.dayStart() + w.dayEnd()) / 2.0, "day" },
                    { sunsetMid, "sunset" }, { night, "night" } };
            }
            std::vector<CurveChannelInfo> channels() const override
            {
                std::vector<CurveChannelInfo> out;
                const Colour tints[3]
                    = { { 1.f, 0.35f, 0.35f, 1.f }, { 0.35f, 1.f, 0.35f, 1.f }, { 0.45f, 0.55f, 1.f, 1.f } };
                for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
                    for (int c = 0; c < 3; ++c)
                    {
                        CurveChannelInfo info;
                        info.id = lowerKind(static_cast<ColourKind>(k)) + "." + kChannel[c];
                        info.label = std::string(colourKindName(static_cast<ColourKind>(k))) + " " + kChannel[c];
                        info.minValue = 0;
                        info.maxValue = 1;
                        info.colour = tints[c];
                        info.readOnly = true;
                        out.push_back(info);
                    }
                return out;
            }
            std::vector<CurveKey> channelKeys(std::string_view channelId) const override
            {
                std::vector<CurveKey> out;
                for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
                    for (int c = 0; c < 3; ++c)
                        if (channelId == lowerKind(static_cast<ColourKind>(k)) + "." + kChannel[c])
                        {
                            const auto kind = static_cast<ColourKind>(k);
                            for (int step = 0; step <= 48; ++step)
                            {
                                const float hour = static_cast<float>(step) * 0.5f;
                                WeatherColour colour
                                    = colourAtHour(mOwner.mPreset.colours[kind], hour, mOwner.mPreset.windows, kind);
                                out.push_back({ hour, channelOf(colour, c) });
                            }
                        }
                return out;
            }
            double durationSeconds() const override { return 24.0; }
            // Read only: the colours are edited in the panel (the curves are what the engine's rule makes of them).
            std::unique_ptr<Command> makeAddKeyCommand(std::string_view, const CurveKey&) override { return nullptr; }
            std::unique_ptr<Command> makeMoveKeyCommand(std::string_view, std::size_t, const CurveKey&) override
            {
                return nullptr;
            }
            std::unique_ptr<Command> makeDeleteKeyCommand(std::string_view, std::size_t) override { return nullptr; }

        private:
            Impl& mOwner;
        };

        Impl(std::filesystem::path path, Preset preset, std::function<double()> hours)
            : mPath(std::move(path))
            , mPreset(preset)
            , mSaved(std::move(preset))
            , mHours(std::move(hours))
            , mAssetId(mPath.generic_string())
            , mProps(*this)
            , mGizmo(*this)
            , mTrack(*this)
        {
        }

        double hour() const
        {
            double h = mHours ? mHours() : 12.0;
            if (!std::isfinite(h))
                h = 12.0;
            h = std::fmod(h, 24.0);
            return h < 0 ? h + 24.0 : h;
        }

        void apply(const std::string& id, const PropertyValue& value)
        {
            if (const Field* f = findField(id); f != nullptr && f->set)
                f->set(mPreset, value);
        }

        std::filesystem::path mPath;
        Preset mPreset;
        Preset mSaved;
        std::function<double()> mHours;
        std::string mAssetId;
        Props mProps;
        Gizmo mGizmo;
        Track mTrack;
    };

    void WeatherDocument::Impl::Gizmo::draw(OverlaySink& sink) const
    {
        const Preset& p = mOwner.mPreset;
        const double hour = mOwner.hour();
        const double x0 = kStripStartX;
        const double span = 24.0 * kMetresPerHour;
        const Colour frame{ 0.8f, 0.8f, 0.85f, 1.f };

        for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
        {
            const auto kind = static_cast<ColourKind>(k);
            const double z0 = (ColourKindCount - 1 - k) * kStripPitch;
            for (int q = 0; q < kQuadsPerStrip; ++q)
            {
                const double h0 = q * 0.25;
                const double h1 = h0 + 0.25;
                const WeatherColour c = colourAtHour(p.colours[kind], static_cast<float>(h0 + 0.125), p.windows, kind);
                const Colour colour{ c.r, c.g, c.b, 1.f };
                const Vec3 a{ x0 + h0 * kMetresPerHour, 0, z0 };
                const Vec3 b{ x0 + h1 * kMetresPerHour, 0, z0 };
                const Vec3 c2{ x0 + h1 * kMetresPerHour, 0, z0 + kStripHeight };
                const Vec3 d{ x0 + h0 * kMetresPerHour, 0, z0 + kStripHeight };
                sink.triangle(a, b, c2, colour, OverlayDepth::AlwaysOnTop);
                sink.triangle(a, c2, d, colour, OverlayDepth::AlwaysOnTop);
            }
            sink.line({ x0, 0, z0 }, { x0 + span, 0, z0 }, frame);
            sink.line({ x0, 0, z0 + kStripHeight }, { x0 + span, 0, z0 + kStripHeight }, frame);
            sink.label({ x0 - 1.8, 0, z0 + kStripHeight / 2.0 }, std::string(colourKindName(kind)), frame);
        }
        // Hour ticks every three hours, below the lowest strip.
        for (int h = 0; h <= 24; h += 6)
        {
            const double x = x0 + h * kMetresPerHour;
            sink.line({ x, 0, -0.1 }, { x, 0, -0.4 }, frame);
            sink.label({ x - 0.6, 0, -0.9 }, hourText(h), frame);
        }
        // The playhead.
        const double top = (ColourKindCount - 1) * kStripPitch + kStripHeight + 0.3;
        const double marker = x0 + hour * kMetresPerHour;
        sink.line({ marker, 0, -0.2 }, { marker, 0, top }, { 1.f, 1.f, 1.f, 1.f });
        sink.label({ marker - 0.6, 0, top + 0.3 }, hourText(hour), { 1.f, 1.f, 1.f, 1.f });

        // The colours now, as four big swatches above the strips, with the storm numbers beside them.
        const double swatchZ = top + 2.2;
        for (int k = 0; k < static_cast<int>(ColourKindCount); ++k)
        {
            const auto kind = static_cast<ColourKind>(k);
            const WeatherColour c = colourAtHour(p.colours[kind], static_cast<float>(hour), p.windows, kind);
            const Colour colour{ c.r, c.g, c.b, 1.f };
            const double sx = x0 + k * 6.0;
            const Vec3 a{ sx, 0, swatchZ };
            const Vec3 b{ sx + 5.0, 0, swatchZ };
            const Vec3 c2{ sx + 5.0, 0, swatchZ + 3.0 };
            const Vec3 d{ sx, 0, swatchZ + 3.0 };
            sink.triangle(a, b, c2, colour, OverlayDepth::AlwaysOnTop);
            sink.triangle(a, c2, d, colour, OverlayDepth::AlwaysOnTop);
            sink.line(a, b, frame);
            sink.line(b, c2, frame);
            sink.line(c2, d, frame);
            sink.line(d, a, frame);
            sink.label({ sx + 0.1, 0, swatchZ - 0.7 }, std::string(colourKindName(kind)) + " " + hexColour(c).substr(1),
                frame); // no "#": the label font has none
        }
        const Derived derived = derivedState(p);
        char text[128];
        std::snprintf(
            text, sizeof(text), "%s  STORM %.2f  INT %.2f", kindName(p.kind), derived.storminess, derived.intensity);
        sink.label({ x0, 0, swatchZ + 5.8 }, text, frame);
        std::snprintf(
            text, sizeof(text), "FOG %.2f  WIND %.2f", fogDepthAtHour(p, static_cast<float>(hour)), p.windSpeed);
        sink.label({ x0, 0, swatchZ + 4.8 }, text, frame);
        std::snprintf(text, sizeof(text), "CLOUDS %.2f  DARK %.2f", derived.cloudCoverage, derived.cloudDarkness);
        sink.label({ x0, 0, swatchZ + 3.8 }, text, frame);
    }

    // ---- the public side --------------------------------------------------------------------------------------------

    WeatherDocument::WeatherDocument(std::unique_ptr<Impl> impl)
        : mImpl(std::move(impl))
    {
    }

    WeatherDocument::~WeatherDocument() = default;

    std::unique_ptr<WeatherDocument> WeatherDocument::open(
        const std::filesystem::path& path, std::function<double()> playheadHours, std::string& error)
    {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size > 1024 * 1024)
        {
            error = path.string() + (ec ? ": cannot read the file" : ": file over 1 MiB");
            return nullptr;
        }
        std::ifstream in(path, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && !in.eof())
        {
            error = path.string() + ": cannot read the file";
            return nullptr;
        }
        Preset preset;
        std::string message;
        if (!fromJson(text, preset, message))
        {
            error = path.string() + message;
            return nullptr;
        }
        return std::unique_ptr<WeatherDocument>(
            new WeatherDocument(std::make_unique<Impl>(path, std::move(preset), std::move(playheadHours))));
    }

    std::unique_ptr<WeatherDocument> WeatherDocument::adopt(
        const std::filesystem::path& path, Preset preset, std::function<double()> playheadHours)
    {
        return std::unique_ptr<WeatherDocument>(
            new WeatherDocument(std::make_unique<Impl>(path, std::move(preset), std::move(playheadHours))));
    }

    std::string_view WeatherDocument::assetId() const
    {
        return mImpl->mAssetId;
    }

    PropertySource& WeatherDocument::properties()
    {
        return mImpl->mProps;
    }

    std::vector<Gizmo*> WeatherDocument::gizmos()
    {
        return { &mImpl->mGizmo };
    }

    std::vector<TimelineTrack*> WeatherDocument::tracks()
    {
        return { &mImpl->mTrack };
    }

    bool WeatherDocument::isDirty() const
    {
        return mImpl->mPreset != mImpl->mSaved;
    }

    bool WeatherDocument::save(std::string& error)
    {
        const std::string text = toJson(mImpl->mPreset);
        const std::filesystem::path temporary = mImpl->mPath.string() + ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            if (!out)
            {
                error = mImpl->mPath.string() + ": cannot write the file";
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                return false;
            }
        }
        std::error_code ec;
        std::filesystem::rename(temporary, mImpl->mPath, ec);
        if (ec)
        {
            error = mImpl->mPath.string() + ": cannot replace the file (" + ec.message() + ")";
            std::filesystem::remove(temporary, ec);
            return false;
        }
        mImpl->mSaved = mImpl->mPreset;
        return true;
    }

    const Preset& WeatherDocument::preset() const
    {
        return mImpl->mPreset;
    }

    const std::filesystem::path& WeatherDocument::path() const
    {
        return mImpl->mPath;
    }

    double WeatherDocument::hour() const
    {
        return mImpl->hour();
    }
}
