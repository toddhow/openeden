// The weather editor module (task 0414, stage I2 of the Community Shaders parity plan). A separate library that Eden
// Studio loads from its fixed list of core systems (decision 0007); the game never does. It opens a weather preset
// (.weather.json) or imports one from the `fallback=Weather_...` lines of a Morrowind openmw.cfg, edits it in a panel
// with a time-of-day scrubber (Studio's playhead, 1 second = 1 hour), and writes the preset and a settings fragment of
// its W1 to W6 look settings. It never writes game data or the user's settings.cfg.

#include "weather_editor_module.hpp"

#include "weather_document.hpp"

#include <openeden/editor_module/module.hpp>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace weather_editor
{
    using namespace openeden::editor;

    namespace
    {
        namespace fs = std::filesystem;

        // The one context of the one loaded module: the document's playhead reads it (an asset type's open function
        // has no context argument).
        EditorContext* sContext = nullptr;

        double playheadHours()
        {
            return sContext != nullptr ? sContext->playheadSeconds() : 12.0;
        }

        std::unique_ptr<AssetDocument> openWeatherAsset(const fs::path& path, std::string& error)
        {
            return WeatherDocument::open(path, &playheadHours, error);
        }

        WeatherDocument* weatherOf(EditorContext* context)
        {
            AssetDocument* active = context != nullptr ? context->activeAsset() : nullptr;
            return dynamic_cast<WeatherDocument*>(active);
        }

        /// A file name made of the characters a weather name has, for the files the module writes.
        std::string fileStem(const std::string& name)
        {
            std::string out;
            for (char c : name)
                out += std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ? c : '_';
            return out.empty() ? std::string("weather") : out;
        }

        fs::path outputFolder(const EditorContext& context)
        {
            const fs::path user = context.userDataPath();
            return user.empty() ? fs::path() : user / "openeden" / "weather";
        }

        bool writeText(const fs::path& path, const std::string& text, std::string& error)
        {
            std::error_code ec;
            fs::create_directories(path.parent_path(), ec);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            if (!out)
            {
                error = "cannot write " + path.string();
                return false;
            }
            return true;
        }

        class WeatherEditorModule final : public EditorModule
        {
        public:
            void registerUi(EditorRegistrar& registrar) override
            {
                mContext = &registrar.context();
                sContext = mContext;

                registrar.registerWorkspace({ "weather", "Weather" });

                PanelDesc panel;
                panel.id = "weather.panel";
                panel.title = "Weather";
                panel.workspaceId = "weather";
                panel.dock = DockArea::Right;
                // The active asset's rows, only when it is a weather preset (another module's asset has a panel of
                // its own).
                panel.source = [this]() -> PropertySource* {
                    WeatherDocument* weather = weatherOf(mContext);
                    return weather != nullptr ? &weather->properties() : nullptr;
                };
                registrar.registerPanel(panel);

                AssetTypeDesc asset;
                asset.formatId = kFormatId;
                asset.fileExtension = kFileExtension;
                asset.label = "Eden Studio weather preset";
                asset.open = &openWeatherAsset;
                registrar.registerAssetType(asset);

                CommandDesc importCommand;
                importCommand.id = "weather.importMorrowind";
                importCommand.label = "Import Morrowind Weather...";
                importCommand.menuPath = "Weather/Import Morrowind Weather...";
                importCommand.handler = [this](EditorContext& context) { importMorrowind(context); };
                importCommand.enabledWhen = [this] { return mContext != nullptr && !outputFolder(*mContext).empty(); };
                registrar.registerCommand(importCommand);

                CommandDesc exportSettings;
                exportSettings.id = "weather.exportSettings";
                exportSettings.label = "Export Settings Fragment";
                exportSettings.menuPath = "Weather/Export Settings Fragment";
                exportSettings.handler = [](EditorContext& context) {
                    WeatherDocument* weather = weatherOf(&context);
                    const fs::path folder = outputFolder(context);
                    if (weather == nullptr || folder.empty())
                        return;
                    const fs::path file = folder / (fileStem(weather->preset().name) + ".settings.cfg");
                    std::string error;
                    if (writeText(file, settingsFragment(weather->preset()), error))
                        context.log(LogLevel::Info,
                            "Wrote the look settings of '" + weather->preset().name + "' to " + file.string()
                                + " (copy the lines you want into settings.cfg)");
                    else
                        context.log(LogLevel::Error, error);
                };
                exportSettings.enabledWhen
                    = [this] { return weatherOf(mContext) != nullptr && !outputFolder(*mContext).empty(); };
                registrar.registerCommand(exportSettings);

                // The viewport shows the clock and the strips for the playhead: redraw it when the playhead moves.
                registrar.subscribe([this](const EditorEvent& event) {
                    if (event.type == EditorEventType::PlayheadChanged && mContext != nullptr)
                        mContext->requestRedraw();
                });
            }

            void shutdown() override
            {
                if (sContext == mContext)
                    sContext = nullptr;
                mContext = nullptr;
            }

        private:
            void importMorrowind(EditorContext& context)
            {
                const fs::path folder = outputFolder(context);
                if (folder.empty())
                {
                    context.log(LogLevel::Error, "Import Morrowind Weather: Studio has no user data folder");
                    return;
                }
                DialogDesc dialog;
                dialog.title = "Import Morrowind Weather";
                dialog.message
                    = "Reads the fallback=Weather_<name>_... lines of an openmw.cfg (the Morrowind.ini import "
                      "writes them) and makes a preset file in the weather folder of the user data.";
                PropertyDesc cfgField;
                cfgField.id = "cfg";
                cfgField.label = "openmw.cfg";
                cfgField.type = PropertyType::String;
                cfgField.tooltip = "Path of the openmw.cfg";
                PropertyDesc weatherField;
                weatherField.id = "weather";
                weatherField.label = "Weather";
                weatherField.type = PropertyType::String;
                weatherField.tooltip
                    = "Clear, Cloudy, Foggy, Overcast, Rain, Thunderstorm, Ashstorm, Blight, Snow, Blizzard";
                dialog.fields = { cfgField, weatherField };
                dialog.initial = { PropertyValue(std::string()), PropertyValue(std::string("Clear")) };
                const auto answer = context.showDialog(dialog);
                if (!answer || answer->size() < 2)
                    return;
                const std::string* cfg = std::get_if<std::string>(&(*answer)[0]);
                const std::string* name = std::get_if<std::string>(&(*answer)[1]);
                if (cfg == nullptr || name == nullptr || cfg->empty())
                {
                    context.log(LogLevel::Warning, "Import Morrowind Weather: no openmw.cfg given");
                    return;
                }
                std::error_code ec;
                const auto size = fs::file_size(fs::path(*cfg), ec);
                if (ec || size > 64u * 1024u * 1024u)
                {
                    context.log(LogLevel::Error, "Import Morrowind Weather: cannot read '" + *cfg + "'");
                    return;
                }
                std::ifstream in(fs::path(*cfg), std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                Preset preset;
                std::string error;
                if (!importFallback(text, *name, preset, error))
                {
                    context.log(LogLevel::Error, "Import Morrowind Weather: " + error);
                    return;
                }
                // What is written must be what the module can open again: refuse a preset the reader would not take.
                Preset check;
                if (!fromJson(toJson(preset), check, error))
                {
                    context.log(LogLevel::Error,
                        "Import Morrowind Weather: the imported weather is not a valid preset" + error);
                    return;
                }
                const fs::path file = folder / (fileStem(preset.name) + kFileExtension);
                if (fs::exists(file, ec))
                {
                    // Never overwrite an author's edits: open what is there.
                    context.log(LogLevel::Warning,
                        "Import Morrowind Weather: " + file.string() + " exists; opening it instead of overwriting it");
                }
                else if (!writeText(file, toJson(preset), error))
                {
                    context.log(LogLevel::Error, "Import Morrowind Weather: " + error);
                    return;
                }
                context.openAsset(file);
                context.requestRedraw();
            }

            EditorContext* mContext = nullptr;
        };

        EditorModule* createModule()
        {
            return new WeatherEditorModule();
        }

        void destroyModule(EditorModule* module)
        {
            delete module;
        }

        const EditorModuleDescriptor sDescriptor{ openeden::editor::kApiVersion, kModuleId, &createModule,
            &destroyModule };
    }

    const EditorModuleDescriptor* moduleDescriptor()
    {
        return &sDescriptor;
    }
}
