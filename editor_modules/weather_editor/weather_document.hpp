#pragma once

// The weather editor's asset (task 0414): one weather preset file (.weather.json) as an Editor Module API 1.4 asset.
// The panel is its PropertySource (every number, colour channel and look setting is a row that edits through an undo
// command; the rows "now.*" and "derived.*" are read only and follow Studio's playhead, 1 second = 1 hour); the
// viewport shows its gizmo (colour strips over the day and a marker at the playhead); the timeline shows a read-only
// curve track of the 12 colour channels as the engine's time-of-day rule blends them.

#include "weather_model.hpp"

#include <openeden/editor_module/types.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace weather_editor
{
    inline constexpr const char* kModuleId = "weather_editor";

    /// How many strips' quarter-hour quads the gizmo draws (96 per strip), exposed for the tests.
    inline constexpr int kQuadsPerStrip = 96;

    class WeatherDocument final : public openeden::editor::AssetDocument
    {
    public:
        /// \param playheadHours returns the hour of day the playhead stands at (called each time a row or the gizmo is
        /// read; may be empty: noon). Null with \a error set (path included) when the file cannot be read.
        static std::unique_ptr<WeatherDocument> open(
            const std::filesystem::path& path, std::function<double()> playheadHours, std::string& error);
        /// A document for a preset that is already on disk at \a path (just written by an import).
        static std::unique_ptr<WeatherDocument> adopt(
            const std::filesystem::path& path, Preset preset, std::function<double()> playheadHours);
        ~WeatherDocument() override;

        // AssetDocument
        std::string_view assetId() const override;
        openeden::editor::PropertySource& properties() override;
        std::vector<openeden::editor::Gizmo*> gizmos() override;
        std::vector<openeden::editor::TimelineTrack*> tracks() override;
        bool isDirty() const override;
        bool save(std::string& error) override;

        const Preset& preset() const;
        const std::filesystem::path& path() const;
        /// The hour of day the playhead stands at, 0 to 24.
        double hour() const;

        /// A property row: see the ids in weather_document.cpp (describe()). Exposed for the tests.
        class Impl;

    private:
        explicit WeatherDocument(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> mImpl;
    };

    /// "HH:MM" of an hour of day (wrapped into 0..24).
    std::string hourText(double hour);
    /// "#rrggbb" of a colour (channels clamped to 0..1).
    std::string hexColour(const WeatherColour& colour);
}
