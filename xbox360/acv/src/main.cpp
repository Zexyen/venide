// Armored Core V (Xbox 360).

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <utility>

#include <rex/app/title_app.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "affogato.h"
#include "frame_rate.h"
#include "generated/default/acv_init.h"
#include "mouse_look.h"
#include "wide_screen.h"

class AcvApp : public rex::app::TitleApp {
 public:
  AcvApp() : TitleApp("acv", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(TitleApp::OnConfigure(settings));
    REX_TRY_VOID(frame_rate::Register(settings));
    REX_TRY_VOID(mouse_look::Register(settings));
    REX_TRY_VOID(wide_screen::Register(settings));
    // The command line can still change these.
    // The game reads low addresses, which crashes it when they are protected.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "runtime.protect_zero", "false"));
    // Room for a device that takes 8 frames at once, see the audio callback in acv_hooks.cpp.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "apu.max_queued_frames", "12"));
    // The game reads back the AC paint that it renders. Without this, ACs are black.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve", "some"));
    // By default the SDK sends all memory in use to the GPU again in every frame. Writes to that
    // memory are watched, so this is not necessary and costs a third of the frame rate.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.clear_memory_page_state", "false"));

    // The game, the update and the saves are next to this program or above its build folder. Without a
    // game there, an AppImage uses the user's data folder, as its own folder is read-only.
    std::filesystem::path root = rex::platform::GetExecutableFolder();
    std::error_code error;
    while (!std::filesystem::exists(root / "assets/default.xex", error)) {
      if (root == root.parent_path()) {
        if (!rex::platform::IsPackagedApp()) return rex::Ok();
        root = rex::platform::GetUserFolder() / "venide";
        break;
      }
      root = root.parent_path();
    }
    const std::pair<const char*, std::filesystem::path> paths[] = {{"title.game_root", root / "assets"},
                                                                   {"title.update_root", root / "update"},
                                                                   {"app.user_root", root / "save"}};
    for (const auto& [name, path] : paths) {
      REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, name, rex::string::PathToUTF8(path)));
    }
    return settings.SetText(rex::SettingLayer::kTitle, "app.config_file", "{app.user_root}/acv.toml");
  }

  std::span<const rex::CLIAction> GetActions() const override {
    static constexpr std::array kActions = {rex::CLIAction{"no-launcher", "Start the game at once"}};
    return kActions;
  }

  rex::Result<void> OnInit() override {
    REX_TRY_VOID(TitleApp::OnInit());
    return affogato::Init(*this);
  }
};

static int AcvMain(AcvApp& app, const rex::CLIArgList& args) {
  if (app.Init(args) && !rex::app::IsShutdownRequested() &&
      (args.Has("no-launcher") || affogato::RunLauncher(app)) && app.LaunchTitle()) {
    app.Run();
  }
  return app.Shutdown();
}
REX_TITLE_APP_MAIN(AcvApp, AcvMain)
