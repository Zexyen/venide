// The program of each game: its defaults, where it finds its files, and the launcher.

#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <rex/app/title_app.h>
#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "affogato.h"
#include "frame_rate.h"
#include "mouse_look.h"
#include "wide_screen.h"

class VenideApp : public rex::app::TitleApp {
 public:
  // The name is also that of the settings file and of the folder for the logs.
  VenideApp(std::string name, rex::kernel::RecompiledModule& module) : TitleApp(name, module), name_(std::move(name)) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(TitleApp::OnConfigure(settings));
    REX_TRY_VOID(frame_rate::Register(settings));
    REX_TRY_VOID(mouse_look::Register(settings));
    REX_TRY_VOID(wide_screen::Register(settings));
    // The command line can still change these.
    // The game reads low addresses, which crashes it when they are protected.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "runtime.protect_zero", "false"));
    // Room for a device that takes 8 frames at once, see the audio callback in hooks.cpp.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "apu.max_queued_frames", "12"));
    // The game reads back the AC paint that it renders. Without this, ACs are black.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve", "some"));
    // By default the SDK sends all memory in use to the GPU again in every frame. Writes to that
    // memory are watched, so this is not necessary and costs a third of the frame rate.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.clear_memory_page_state", "false"));

    // The game, the update and the saves are next to this program or above its build folder. Without a
    // game there, the launcher puts it next to the program. An AppImage uses the user's data folder, as
    // its own folder is read-only.
    // ACV has no folder of its own there, as its first releases had none and must find their saves.
    const std::string folder = name_ == "acv" ? "" : name_;
    std::filesystem::path above = rex::platform::GetExecutableFolder();
    std::error_code error;
    while (!std::filesystem::exists(above / folder / "assets/default.xex", error)) {
      if (above == above.parent_path()) {
        above = rex::platform::IsPackagedApp() ? rex::platform::GetUserFolder() / "venide"
                                               : rex::platform::GetExecutableFolder();
        break;
      }
      above = above.parent_path();
    }
    const std::filesystem::path root = above / folder;
    if (name_ == "acvd") acv_saves_ = above / "save" / kAcvSaves;
    const std::pair<const char*, std::filesystem::path> paths[] = {{"title.game_root", root / "assets"},
                                                                   {"title.update_root", root / "update"},
                                                                   {"app.user_root", root / "save"}};
    for (const auto& [name, path] : paths) {
      REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, name, rex::string::PathToUTF8(path)));
    }
    return settings.SetText(rex::SettingLayer::kTitle, "app.config_file", "{app.user_root}/" + name_ + ".toml");
  }

  std::span<const rex::CLIAction> GetActions() const override {
    static constexpr std::array kActions = {rex::CLIAction{"no-launcher", "Start the game of this program at once"},
                                            rex::CLIAction{"acv", "Start Armored Core V at once"},
                                            rex::CLIAction{"acvd", "Start Armored Core: Verdict Day at once"}};
    return kActions;
  }

  rex::Result<void> OnInit() override {
    REX_TRY_VOID(TitleApp::OnInit());
    CopyAcvSaves();
    return affogato::Init(*this);
  }

 private:
  // The SDK's only profile, and the title ID of ACV.
  static constexpr char kAcvSaves[] = "B13EBABEBABEBABE/4E4D084F";

  // Verdict Day can import an ACV save, but it only looks in its own save folder. It never writes to
  // these, so a new copy at every start keeps them up to date.
  void CopyAcvSaves() const {
    std::error_code error;
    if (acv_saves_.empty() || !std::filesystem::exists(acv_saves_, error)) return;
    const std::filesystem::path to = REX_PATHS().user_root.Get() / kAcvSaves;
    std::filesystem::create_directories(to, error);
    if (!error) {
      std::filesystem::copy(
          acv_saves_, to,
          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, error);
    }
    if (error) REXLOG_WARN("The Armored Core V saves cannot be copied for the import: {}", error.message());
  }

  std::filesystem::path acv_saves_;
  std::string name_;
};

inline int RunVenide(VenideApp& app, const rex::CLIArgList& args) {
  using affogato::Decision;
  std::optional<Decision> decision = affogato::GetDecision(args);
  if (decision == Decision::kOtherGame) return affogato::RunOtherGame(args);
  if (app.Init(args) && !rex::app::IsShutdownRequested()) {
    if (!decision) decision = affogato::RunLauncher(app);
    if (decision == Decision::kStart && app.LaunchTitle()) app.Run();
  }
  const int code = app.Shutdown();
  return decision == Decision::kOtherGame ? affogato::RunOtherGame(args) : code;
}
