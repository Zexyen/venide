// The shape of the picture. Missions get wider, with the HUD in the middle; menus and movies stay
// 16:9.

#pragma once

#include <rex/setting.h>

namespace wide_screen {

// Adds the setting acv.aspect_ratio. Call from OnConfigure.
rex::Result<void> Register(rex::SettingsRegistry& settings);

}  // namespace wide_screen
