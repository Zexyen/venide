// The frame rate limit, and the game code that counts frames instead of time.

#include "frame_rate.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <unordered_map>

#include <rex/platform/thread.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>
#include <rex/types.h>

namespace {

struct Settings final : rex::SettingOwner {
  Settings() : SettingOwner("acv") {}
  REX_SETTING(f64, frame_rate, 30.0,
              "Most frames per second. 30 keeps the timing of the console, 0 is no limit",
              rex::Range{0.0, 1000.0});
};

Settings& GetSettings() {
  static Settings settings;
  return settings;
}

// Whether the hooks below keep the time of the game. They do not at 30 with VSync on: then the
// vertical blanks of the emulated console do it, as on the console.
std::atomic<bool> g_unlocked = false;
bool Unlocked() { return g_unlocked; }

// Vertical blanks for which the console shows each frame: 1 in menus, 2 in missions.
std::atomic<int> g_console_vblanks = 1;

// How many frames of the console this frame lasts, and the average of the last frames.
std::atomic<double> g_steps = 1;
std::atomic<double> g_average_steps = 1;

// The number of frames of the console that end in this frame: 0 or 1.
std::atomic<int> g_ticks = 1;

// The time of one frame on the console, in seconds.
double ConsoleFrame() { return g_console_vblanks / 60.0; }

float Load(const uint8_t* base, uint32_t address) {
  return *reinterpret_cast<const rex::be_f32*>(base + address);
}

// The number of frames that lasts as long as `count` frames on the console.
int Frames(int count) { return std::max<int>(std::lround(count / g_average_steps.load()), 1); }

}  // namespace

REX_EXTERN(__imp__IsFalling);

rex::Result<void> frame_rate::Register(rex::SettingsRegistry& settings) {
  return settings.Register(GetSettings());
}

// The present mode of a frame: 1 to 4 wait for that many vertical blanks, 5 does not wait.
REX_MIDASM_HOOK(PresentMode, (PPCRegister& mode)) {
  if (mode.u32 != 5) g_console_vblanks = std::clamp<int>(mode.s32, 1, 4);
  if (Unlocked()) mode.u64 = 5;
}

// The main loop sleeps until this percentage of 1/60 second has passed.
REX_MIDASM_HOOK(FrameLimit, (PPCRegister& percent)) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next;  // Only the main thread runs this.
  if (!Unlocked()) return;
  percent.f64 = 0;
  double rate = GetSettings().frame_rate.Get();
  if (rate <= 0) return;
  if (rate == 30) rate = 60.0 / g_console_vblanks;
  const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1 / rate));
  const auto now = Clock::now();
  next = std::max(next + period, now);
  // After a long frame, go on from now instead of catching up.
  rex::platform::SleepFor(next - now);
}

// The start of a game frame, with its time in seconds.
REX_MIDASM_HOOK(FrameTime, (PPCRegister& seconds)) {
  static double phase = 0;  // Only the main thread runs this.
  // Without VSync the SDK sends 1000 vertical blanks per second, which limit nothing.
  const auto vsync = rex::GetSettingsRegistry().Find("gpu.vsync");
  g_unlocked = GetSettings().frame_rate.Get() != 30 || (vsync && (*vsync)->GetText() == "false");
  if (!Unlocked()) {
    g_steps = g_average_steps = g_ticks = 1;
    return;
  }
  const double steps = std::clamp(seconds.f64, 1e-4, 0.1) * 60 / g_console_vblanks;
  g_steps = steps;
  phase += steps;
  g_ticks = phase >= 1;
  phase = std::min(phase - g_ticks, 1.0);
  // Bounded, one long frame while the game loads must not change the average much.
  const double average = g_average_steps;
  g_average_steps = average + 0.1 * (std::clamp(steps, average / 2, average * 1.5) - average);
}

// The game moves most things by the time of the frame. The code below does a fixed amount of work in
// each frame. The hooks change its constants so that the result after a time is the same at any rate.

// A value that is multiplied by this factor in each frame.
REX_MIDASM_HOOK(Decay, (PPCRegister& factor)) { factor.f64 = std::pow(factor.f64, g_steps.load()); }

// The part of the way to its target that a value goes in each frame.
REX_MIDASM_HOOK(Blend, (PPCRegister& part)) { part.f64 = 1 - std::pow(1 - part.f64, g_steps.load()); }

// An amount that is added in each frame.
REX_MIDASM_HOOK(PerFrame, (PPCRegister& amount)) { amount.f64 *= g_steps; }

// An amount for the time of the frame that changes a whole number, which drops the fraction in each
// frame. Smaller amounts would lose more, or all of it. So the frames in which a frame of the console
// ends get its whole amount, and the others get none.
REX_MIDASM_HOOK(WholeAmount, (PPCRegister& amount)) { amount.f64 *= g_ticks / g_steps; }

// Acceleration, taken as the change of speed since the last frame.
REX_MIDASM_HOOK(PerFrameChange, (PPCRegister& change)) { change.f64 /= g_steps; }

// The smoothed speed of a moving sound: 0.1 of the way to the target, divided by 60.
REX_MIDASM_HOOK(SoundSpeed, (PPCRegister& part)) {
  part.f64 = (1 - std::pow(1 - part.f64 * 60, g_steps.load())) / 60;
}

// The recoil of the AC: a shot adds to the speed, and each frame adds the speed to the angle and
// keeps 0.1 of it. Here the shot counts for a frame of the console, and the angle gets the part of
// the speed that the frame stands for.
REX_MIDASM_HOOK(RecoilShot, (PPCRegister& seconds)) {
  if (Unlocked()) seconds.f64 = ConsoleFrame();
}
REX_MIDASM_HOOK(RecoilAngle, (PPCRegister& speed)) {
  speed.f64 *= (1 - std::pow(0.1, g_steps.load())) / 0.9;
}

// A flash that shrinks by 0.3 of what is left of it after it faded by 0.35.
REX_MIDASM_HOOK(FlashShrink, (PPCRegister& part)) {
  const double left = std::pow(1 - 0.35, g_steps.load());
  if (Unlocked()) part.f64 = 0.3 * 0.65 / 0.35 * (1 - left) / left;
}

// How long a held button waits before it repeats, and between repeats. A count of n takes n + 1 frames.
REX_MIDASM_HOOK(MenuRepeat, (PPCRegister& frames)) { frames.s64 = Frames(frames.s32 + 1) - 1; }

// Whether something happened in the last 5 frames.
REX_MIDASM_HOOK(LastFrames, (PPCRegister& frame)) { frame.s64 += 5 - Frames(5); }

// Counters that go down by 1 in each frame, for example until a unit decides again what to do.
REX_MIDASM_HOOK(Countdown, (PPCRegister& count)) { count.s64 += 1 - g_ticks; }

// How many frames a movie waits for its next picture before it ends.
REX_MIDASM_HOOK(CountUp, (PPCRegister& count)) { count.s64 += g_ticks - 1; }

// The time until a weapon can fire again. The console fires in the second frame that starts after
// the time has passed, so the time is in effect rounded up to whole frames, plus one.
REX_MIDASM_HOOK(FireInterval, (PPCRegister& seconds)) {
  if (!Unlocked()) return;
  const double frame = ConsoleFrame();
  // Half a frame less than the wanted time, so that rounding cannot add a frame.
  seconds.f64 = (std::ceil(seconds.f64 / frame) + 1 - g_average_steps * 1.5) * frame;
}

// The part of that time that has passed. It must not be below 0.
REX_MIDASM_HOOK(FireProgress, (PPCRegister& part)) { part.f64 = std::max(part.f64, 0.0); }

// What the hook below keeps for an AC. The key is the guest address of its movement.
struct Jump {
  double last = 0;   // The vertical speed in the last frame.
  double start = 0;  // The speed at the start of the fall, 0 if that is over.
};
std::mutex g_jumps_mutex;
std::unordered_map<uint32_t, Jump> g_jumps;

// Whether an AC falls. If it does, a held jump button slows the fall from the next frame on. The
// console sees this up to a frame late, and the speed of that moment stays for the whole fall. Wait
// for the speed at which the console would see it, counted in its frames from the start of the fall.
REX_HOOK_RAW(IsFalling) {
  const uint32_t ac = ctx.r3.u32;
  __imp__IsFalling(ctx, base);
  if (!Unlocked()) return;
  std::lock_guard lock(g_jumps_mutex);
  Jump& jump = g_jumps[ac];
  const double speed = Load(base, ac + 612);
  if (speed > jump.last && speed > 0) jump.start = speed;
  jump.last = speed;
  if (ctx.r3.u32 == 0 || jump.start == 0) return;
  // Speeds are for 1/60 second, and gravity is the change of the speed in that time.
  const double gravity = Load(base, ac + 424) * g_console_vblanks;
  const double seen = jump.start - (std::floor(jump.start / gravity) + 1) * gravity;
  if (gravity > 0 && speed > seen + gravity * g_steps / 2) {
    ctx.r3.u64 = 0;
  } else {
    jump.start = 0;
  }
}

#include "frame_rate_sites.h"
