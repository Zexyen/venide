// Armored Core V (Xbox 360).

#include <rex/app/title_app.h>

#include "generated/default/acv_init.h"

class AcvApp : public rex::app::TitleApp {
 public:
  AcvApp() : TitleApp("acv", GetRecompiledModule()) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    REX_TRY_VOID(TitleApp::OnConfigure(settings));
    // The command line can still change these.
    // The game reads low addresses, which crashes it when they are protected.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "runtime.protect_zero", "false"));
    // Room for a device that takes 8 frames at once, see the audio callback in acv_hooks.cpp.
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, "apu.max_queued_frames", "12"));
    // The game reads back the AC paint that it renders. Without this, ACs are black.
    return settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve", "some");
  }
};

REX_TITLE_APP(AcvApp)
