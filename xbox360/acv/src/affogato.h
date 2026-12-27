// Affogato: the launcher and the in-game settings panel (F9). Both draw with ImGui in the game's window.

#pragma once

#include <rex/app/title_app.h>

namespace affogato {

// Adds the font and the F9 panel. Call from OnInit.
rex::Result<void> Init(rex::app::TitleApp& app);

// Shows the launcher until the player starts the game or leaves. True when the game must start.
bool RunLauncher(rex::app::TitleApp& app);

// True while the panel takes the controller, and after that until the buttons are let go.
// buttons_down is what the player holds now.
bool TakesPad(bool buttons_down);

}  // namespace affogato
