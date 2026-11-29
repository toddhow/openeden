#ifndef OPENEDEN_COMPONENTS_UI_LUA_RENDEROVERLAYPACKAGE_H
#define OPENEDEN_COMPONENTS_UI_LUA_RENDEROVERLAYPACKAGE_H

#include <memory>

#include <sol/forward.hpp>

#include <components/render/renderoverlay.hpp>

namespace UiLua
{
    /// The package `openeden.renderoverlay` (task 0402): the rendering settings overlay's model for its Lua panel
    /// (files/data/openeden/renderoverlay.lua). Ids are the model's (feature * 2 for a switch, feature * 2 + 1 for a
    /// strength); the panel calls only these:
    ///
    ///   groups() -> { name, ... }
    ///   features() -> { { group, label, toggle (id or nil), strength (id or nil), min, max, step, live, needs }, ... }
    ///   get(id) -> number          set(id, number)          restart(id) -> boolean
    ///   revision() -> number       dirty() -> boolean       save() -> boolean       reset(featureIndex)
    ///   timers() -> valid, frameMs, haveGpu, mainMs, gpuMs        (the last second's averages, no table made)
    ///
    /// A bad id raises a Lua error naming the function; `get` and `set` of an id that does not exist are ignored.
    sol::table makeRenderOverlayPackage(sol::state_view lua, std::shared_ptr<Render::Overlay::Model> model);
}

#endif
