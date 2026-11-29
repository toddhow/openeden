#include "renderoverlaypackage.hpp"

#include <stdexcept>
#include <string>
#include <tuple>

#include <sol/sol.hpp>

namespace UiLua
{
    namespace
    {
        std::size_t idArg(const sol::object& value, const char* function, std::size_t limit)
        {
            if (value.get_type() != sol::type::number)
                throw std::runtime_error(std::string("openeden.renderoverlay.") + function + ": id must be a number");
            const double number = value.as<double>();
            if (!(number >= 0.0 && number < static_cast<double>(limit)))
                throw std::runtime_error(std::string("openeden.renderoverlay.") + function + ": id out of range");
            return static_cast<std::size_t>(number);
        }
    }

    sol::table makeRenderOverlayPackage(sol::state_view lua, std::shared_ptr<Render::Overlay::Model> model)
    {
        if (model == nullptr)
            throw std::runtime_error("openeden.renderoverlay: no model");
        sol::table t(lua, sol::create);

        t["groups"] = [model](sol::this_state state) {
            sol::state_view view(state);
            sol::table result(view, sol::create);
            int index = 1;
            for (const std::string_view group : Render::Overlay::groups())
                result[index++] = std::string(group);
            return result;
        };
        t["features"] = [model](sol::this_state state) {
            sol::state_view view(state);
            sol::table result(view, sol::create);
            int index = 1;
            for (std::size_t i = 0; i < Render::Overlay::features().size(); ++i)
            {
                const Render::Overlay::Feature& feature = Render::Overlay::features()[i];
                sol::table row(view, sol::create);
                row["group"] = std::string(feature.group);
                row["label"] = std::string(feature.label);
                if (model->exists(Render::Overlay::toggleId(i)))
                    row["toggle"] = static_cast<double>(Render::Overlay::toggleId(i));
                if (model->exists(Render::Overlay::strengthId(i)))
                {
                    row["strength"] = static_cast<double>(Render::Overlay::strengthId(i));
                    row["strengthKey"] = std::string(feature.strengthKey);
                }
                row["min"] = feature.min;
                row["max"] = feature.max;
                row["step"] = feature.step;
                row["live"] = feature.strengthLive;
                row["needs"] = std::string(feature.needs);
                row["index"] = static_cast<double>(i);
                result[index++] = row;
            }
            return result;
        };
        t["get"] = [model](sol::object id) { return model->value(idArg(id, "get", model->idCount())); };
        t["set"] = [model](sol::object id, sol::object value) {
            if (value.get_type() != sol::type::number)
                throw std::runtime_error("openeden.renderoverlay.set: value must be a number");
            model->set(idArg(id, "set", model->idCount()), value.as<float>());
        };
        t["restart"] = [model](sol::object id) { return model->needsRestart(idArg(id, "restart", model->idCount())); };
        t["revision"] = [model]() { return static_cast<double>(model->revision()); };
        t["dirty"] = [model]() { return model->dirty(); };
        t["save"] = [model]() { return model->save(); };
        t["reset"] = [model](sol::object index) { model->resetFeature(idArg(index, "reset", model->featureCount())); };
        t["timers"] = [model]() {
            const Render::Overlay::Timers& timers = model->timers();
            return std::make_tuple(timers.valid, timers.frameMs, timers.haveGpu, timers.mainMs, timers.gpuMs);
        };
        return t;
    }
}
