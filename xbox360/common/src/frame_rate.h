// The frame rate limit, and the game code that counts frames instead of time.

#pragma once

#include <rex/setting.h>

namespace frame_rate {

// Adds the setting acv.frame_rate. Call from OnConfigure.
rex::Result<void> Register(rex::SettingsRegistry& settings);

}  // namespace frame_rate
