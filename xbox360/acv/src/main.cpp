// Armored Core V (Xbox 360).

#include <rex/app/title_app.h>

#include "generated/default/acv_init.h"

class AcvApp : public rex::app::TitleApp {
 public:
  AcvApp() : TitleApp("acv", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(TitleApp::OnConfigure(settings));
    // Both come from Xenia's reports on the game. The command line can still change them.
    // The game reads low addresses, which crashes it when they are protected.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "runtime.protect_zero", "false"));
    // The game reads back the AC paint that it renders. Without this, ACs are black.
    return settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve", "some");
  }
};

REX_TITLE_APP(AcvApp)
