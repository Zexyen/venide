// Mouse and keyboard: the default keys, and a mouse that turns the AC by itself.

#pragma once

#include <rex/result.h>
#include <rex/settings_registry.h>

namespace mouse_look {

rex::Result<void> Register(rex::SettingsRegistry& settings);

// One call for each frame. Holds the mouse during a mission, unless a panel needs it.
void Update(bool panel_open);

}  // namespace mouse_look
