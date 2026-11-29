#pragma once

// The weather editor module (task 0414): the descriptor Eden Studio loads from its core list. The sources without the
// entry point are an object library the tests link as well.

#include <openeden/editor_module/module.hpp>

namespace weather_editor
{
    const openeden::editor::EditorModuleDescriptor* moduleDescriptor();
}
