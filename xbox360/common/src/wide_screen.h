// The shape of the picture. The 3D view gets wider, the HUD and the menus keep their shape in the
// middle.

#pragma once

#include <rex/setting.h>

namespace wide_screen {

// Adds the setting acv.aspect_ratio. Call from OnConfigure.
rex::Result<void> Register(rex::SettingsRegistry& settings);

}  // namespace wide_screen
