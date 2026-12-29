// Fixes for the games.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#include <rex/kernel/object/kernel_thread.h>
#include <rex/platform/thread.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>

#include "affogato.h"
#include "mouse_look.h"

REX_EXTERN(__imp__PaintPart);
REX_EXTERN(__imp__PaintEmblem);
REX_EXTERN(__imp__MixAudioFrame);
REX_EXTERN(__imp__GetPadState);
REX_EXTERN(__imp__GetPadKeystroke);
REX_EXTERN(__imp__UpdateTitle);

// The movie stop thread waits forever for a PulseEvent, and a pulse sent while it is busy is lost:
// the game then hangs when a movie opens or is skipped. Wait 16 ms at a time instead, the thread
// rechecks its request flags after every wait.
REX_MIDASM_HOOK(MovieStopWait, (PPCRegister& timeout_us)) {
  timeout_us.s64 = 16000;
}

// The draw thread polls without a pause while two frames wait for the display, which keeps a whole CPU
// core busy at any limited frame rate. Sleep between the polls, the frames in the queue hide the delay.
// It has to be the kernel's sleep, as that one ends the thread when the game closes. With a plain sleep
// the SDK rarely gets to stop this loop, so closing the game could take most of a minute (#23).
REX_MIDASM_HOOK(FrameQueueWait, (PPCRegister& queued)) {
  if (queued.u32 >= 2) rex::kernel::KernelThread::SleepFor(std::chrono::microseconds(200));
}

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
REX_HOOK_RAW(PaintPart) {
  ExactReadback exact;
  __imp__PaintPart(ctx, base);
}

// Emblem of one AC part.
REX_HOOK_RAW(PaintEmblem) {
  ExactReadback exact;
  __imp__PaintEmblem(ctx, base);
}

// Callback that mixes one audio frame. The console calls it every 5.33 ms. The SDK calls it once per
// frame that the sound device takes, so a device with a big buffer gets 4 or more calls at once.
// Voices then stutter and take up to 8 times longer, and the mission waits for them. Space the calls
// out, a little faster than the console so that the queue fills up again.
// shortcut: a device that takes over 12 frames (3072 samples) at once has gaps, raise
// apu.max_queued_frames if one turns up.
REX_HOOK_RAW(MixAudioFrame) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next;  // Only the audio worker thread runs this.
  // The standard sleep rounds up to whole milliseconds on Windows. With 1 ms timer ticks that can make it
  // 6 ms per call, then the queue runs empty and the sound has gaps all the time. I only tested that with
  // simulated ticks on Linux, not on a real Windows PC.
  const auto wait = std::chrono::ceil<std::chrono::microseconds>(next - Clock::now());
  if (wait.count() > 0) rex::platform::SleepFor(wait);
  // Catch up if a sleep took too long, but only by 2 ms, otherwise the calls bunch up again.
  next = std::max(next, Clock::now() - std::chrono::microseconds(2000)) + std::chrono::microseconds(5000);
  __imp__MixAudioFrame(ctx, base);
}

// When the PRESS START screen was last updated.
static std::atomic<std::chrono::steady_clock::time_point> g_title{};

REX_HOOK_RAW(UpdateTitle) {
  g_title = std::chrono::steady_clock::now();
  __imp__UpdateTitle(ctx, base);
}

// The controller works the Affogato panel while it is open, so the game must not see it.
// XInputGetState(user, state). The buttons, triggers and sticks are 12 bytes after the packet number.
REX_HOOK_RAW(GetPadState) {
  const uint32_t state = ctx.r4.u32;
  __imp__GetPadState(ctx, base);
  if (ctx.r3.u32 != 0) return;
  uint8_t* pad = base + state + 4;
  static constexpr uint8_t kNeutral[12] = {};
  const bool panel = affogato::TakesPad(std::memcmp(pad, kNeutral, 4) != 0);
  if (panel) std::memset(pad, 0, sizeof kNeutral);
  // Start is Escape on the keyboard, which is hard to guess on PRESS START. Enter and Space are A,
  // so A counts as Start there too (#31).
  if ((pad[0] & 0x10) && std::chrono::steady_clock::now() - g_title.load() < std::chrono::milliseconds(100)) {
    pad[1] |= 0x10;
  }
  mouse_look::Update(panel);
}

// XInputGetKeystroke(user, flags, keystroke).
REX_HOOK_RAW(GetPadKeystroke) {
  __imp__GetPadKeystroke(ctx, base);
  if (ctx.r3.u32 == 0 && affogato::TakesPad(true)) ctx.r3.u64 = 0x10D2;  // ERROR_EMPTY
}

#include "hooks_sites.h"
