#ifndef OPENEDEN_APPS_OPENMW_MWRENDER_RENDEROVERLAYSTORE_H
#define OPENEDEN_APPS_OPENMW_MWRENDER_RENDEROVERLAYSTORE_H

#include <filesystem>
#include <string>

#include <components/render/renderoverlay.hpp>
#include <components/settings/values.hpp>

namespace MWRender
{
    /// The rendering overlay's values in the game's settings (task 0402). A value is written through its
    /// `Settings::SettingValue`, which the engine reads (`Settings::rendering().mHdrExposure` ...), and so also reaches
    /// settings.cfg's user settings. A key with no SettingValue (none in the catalogue, a test checks) falls back to
    /// the manager's own map.
    class SettingsValueStore final : public Render::Overlay::ValueStore
    {
    public:
        explicit SettingsValueStore(std::filesystem::path userFile)
            : mUserFile(std::move(userFile))
        {
        }

        bool getBool(std::string_view category, std::string_view key) const override
        {
            if (auto* value = Settings::find<bool>(category, key))
                return value->get();
            return Settings::Manager::getBool(key, category);
        }

        float getFloat(std::string_view category, std::string_view key) const override
        {
            if (auto* value = Settings::find<float>(category, key))
                return value->get();
            return Settings::Manager::getFloat(key, category);
        }

        void setBool(std::string_view category, std::string_view key, bool value) override
        {
            if (auto* setting = Settings::find<bool>(category, key))
                setting->set(value);
            else
                Settings::Manager::setBool(key, category, value);
        }

        void setFloat(std::string_view category, std::string_view key, float value) override
        {
            if (auto* setting = Settings::find<float>(category, key))
                setting->set(value);
            else
                Settings::Manager::setFloat(key, category, value);
        }

        bool save() override
        {
            try
            {
                Settings::Manager::saveUser(mUserFile);
                return true;
            }
            catch (const std::exception&)
            {
                return false;
            }
        }

    private:
        std::filesystem::path mUserFile;
    };
}

#endif
