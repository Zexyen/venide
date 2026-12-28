// Affogato: the launcher and the in-game settings panel (F9). Both draw with ImGui in the game's window.

#pragma once

#include <optional>

#include <rex/app/title_app.h>
#include <rex/cli.h>

namespace affogato {

// Each game is a program of its own, and a download has them in one folder.
struct Game {
  const char* name;  // Of the program, and of the option that starts the game at once.
  const char* title;
};
inline constexpr Game kGames[] = {{"acv", "Armored Core V"}, {"acvd", "Armored Core: Verdict Day"}};

// Adds the font and the F9 panel. Call from OnInit.
rex::Result<void> Init(rex::app::TitleApp& app);

enum class Decision { kStart, kExit, kOtherGame };

// What the command line asks for. Nothing when the launcher must open.
std::optional<Decision> GetDecision(const rex::CLIArgList& args);

// Shows the launcher until the player starts a game or leaves.
Decision RunLauncher(rex::app::TitleApp& app);

// Runs the program of the other game in place of this one. Returns the exit code.
int RunOtherGame(const rex::CLIArgList& args);

// True while the panel takes the controller, and after that until the buttons are let go.
// buttons_down is what the player holds now.
bool TakesPad(bool buttons_down);

}  // namespace affogato
