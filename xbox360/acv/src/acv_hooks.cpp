// Armored Core V (Xbox 360) hooks and overrides. The addresses are those of Title Update 3.

#include "generated/default/acv_funcs.h"

#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

#include <rex/platform/thread.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>

#include "affogato.h"
#include "mouse_look.h"

REX_EXTERN(__imp__sub_829598F8);
REX_EXTERN(__imp__sub_8295A420);
REX_EXTERN(__imp__sub_83305110);
REX_EXTERN(__imp__sub_82BAE170);
REX_EXTERN(__imp__sub_82BAE248);

// The movie stop thread waits forever for a PulseEvent, and a pulse sent while it is busy is lost:
// the game then hangs when a movie opens or is skipped. Wait 16 ms at a time instead, the thread
// rechecks its request flags after every wait.
REX_MIDASM_HOOK(MovieStopWait, (PPCRegister& timeout_us)) {
  timeout_us.s64 = 16000;
}
REX_MIDASM_AT(MovieStopWait, 0x824417F0, after, r4);

// The draw thread polls without a pause while two frames wait for the display, which keeps a whole CPU
// core busy at any limited frame rate. Sleep between the polls, the frames in the queue hide the delay.
REX_MIDASM_HOOK(FrameQueueWait, (PPCRegister& queued)) {
  if (queued.u32 >= 2) rex::platform::SleepFor(std::chrono::microseconds(200));
}
REX_MIDASM_AT(FrameQueueWait, 0x82B11A00, after, r10);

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
    // A draw whose shader is still being compiled is skipped. The image is painted only once, so
    // the part would stay black.
    (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "gpu.xenos.async_shader_compilation",
                                 running ? "false" : "true");
  }
};

// Paint of one AC part.
REX_HOOK_RAW(sub_829598F8) {
  ExactReadback exact;
  __imp__sub_829598F8(ctx, base);
}

// Emblem of one AC part.
REX_HOOK_RAW(sub_8295A420) {
  ExactReadback exact;
  __imp__sub_8295A420(ctx, base);
}

// Callback that mixes one audio frame. The console calls it every 5.33 ms. The SDK calls it once per
// frame that the sound device takes, so a device with a big buffer gets 4 or more calls at once.
// Voices then stutter and take up to 8 times longer, and the mission waits for them. Space the calls
// out, a little faster than the console so that the queue fills up again.
// shortcut: a device that takes over 12 frames (3072 samples) at once has gaps, raise
// apu.max_queued_frames if one turns up.
REX_HOOK_RAW(sub_83305110) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next;  // Only the audio worker thread runs this.
  std::this_thread::sleep_until(next);
  next = Clock::now() + std::chrono::microseconds(5000);
  __imp__sub_83305110(ctx, base);
}

// The controller works the Affogato panel while it is open, so the game must not see it.
// XInputGetState(user, state). The buttons, triggers and sticks are 12 bytes after the packet number.
REX_HOOK_RAW(sub_82BAE170) {
  const uint32_t state = ctx.r4.u32;
  __imp__sub_82BAE170(ctx, base);
  if (ctx.r3.u32 != 0) return;
  uint8_t* pad = base + state + 4;
  static constexpr uint8_t kNeutral[12] = {};
  const bool panel = affogato::TakesPad(std::memcmp(pad, kNeutral, 4) != 0);
  if (panel) std::memset(pad, 0, sizeof kNeutral);
  mouse_look::Update(panel);
}

// XInputGetKeystroke(user, flags, keystroke).
REX_HOOK_RAW(sub_82BAE248) {
  __imp__sub_82BAE248(ctx, base);
  if (ctx.r3.u32 == 0 && affogato::TakesPad(true)) ctx.r3.u64 = 0x10D2;  // ERROR_EMPTY
}
