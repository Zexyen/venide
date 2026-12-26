// Armored Core V (Xbox 360) hooks and overrides.

#include "generated/default/acv_funcs.h"

#include <mutex>

#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>

REX_EXTERN(__imp__sub_82947D08);
REX_EXTERN(__imp__sub_82948830);

// The movie stop thread waits forever for a PulseEvent, and a pulse sent while it is busy is lost:
// the game then hangs when a movie opens or is skipped. Wait 16 ms at a time instead, the thread
// rechecks its request flags after every wait.
REX_MIDASM_HOOK(MovieStopWait, (PPCRegister& timeout_us)) {
  timeout_us.s64 = 16000;
}
REX_MIDASM_AT(MovieStopWait, 0x8243B6D0, after, r4);

// Exact copies of rendered images wait for the GPU, which halves the frame rate when always on.
// "some" copies only the first render to an address. The game paints every AC part in one shared
// image, so parts got the paint of another part, or black. Both functions below render an image
// and lock it for the CPU before they return, so exact copies are needed only while they run.
class ExactReadback {
 public:
  ExactReadback() { Change(+1); }
  ~ExactReadback() { Change(-1); }

 private:
  static void Change(int by) {
    static std::mutex mutex;
    static int running = 0;
    std::lock_guard lock(mutex);
    running += by;
    // A mode that the user chose ranks above the title layer, so it stays.
    (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "gpu.xenos.readback_resolve",
                                 running ? "full" : "some");
  }
};

// Paint of one AC part.
REX_HOOK_RAW(sub_82947D08) {
  ExactReadback exact;
  __imp__sub_82947D08(ctx, base);
}

// Emblem of one AC part.
REX_HOOK_RAW(sub_82948830) {
  ExactReadback exact;
  __imp__sub_82948830(ctx, base);
}
