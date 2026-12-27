// The frame rate limit, and the game code that counts frames instead of time. The addresses are
// those of Title Update 3.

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

REX_EXTERN(__imp__sub_82797B00);

rex::Result<void> frame_rate::Register(rex::SettingsRegistry& settings) {
  return settings.Register(GetSettings());
}

// The present mode of a frame: 1 to 4 wait for that many vertical blanks, 5 does not wait.
REX_MIDASM_HOOK(PresentMode, (PPCRegister& mode)) {
  if (mode.u32 != 5) g_console_vblanks = std::clamp<int>(mode.s32, 1, 4);
  if (Unlocked()) mode.u64 = 5;
}
REX_MIDASM_AT(PresentMode, 0x82CA649C, after, r28);
REX_MIDASM_AT(PresentMode, 0x82CA64F4, after, r30);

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
REX_MIDASM_AT(FrameLimit, 0x82B0DE94, before, f27);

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
REX_MIDASM_AT(FrameTime, 0x82B0DDB0, before, f1);

// The game moves most things by the time of the frame. The code below does a fixed amount of work in
// each frame. The hooks change its constants so that the result after a time is the same at any rate.

// A value that is multiplied by this factor in each frame.
REX_MIDASM_HOOK(Decay, (PPCRegister& factor)) { factor.f64 = std::pow(factor.f64, g_steps.load()); }
REX_MIDASM_AT(Decay, 0x8251CE8C, after, f13);  // A menu animation.
REX_MIDASM_AT(Decay, 0x8257DA1C, after, f0);   // The turn of a marker to its target.
REX_MIDASM_AT(Decay, 0x827D4CB4, after, f0);   // The recoil of the AC.
REX_MIDASM_AT(Decay, 0x827D6634, after, f13);  // The lean of the AC, old part. See Blend.
REX_MIDASM_AT(Decay, 0x8281057C, after, f0);   // The charge of a weapon that is let go.
REX_MIDASM_AT(Decay, 0x829B73B4, after, f3);   // The camera shake.

// The part of the way to its target that a value goes in each frame.
REX_MIDASM_HOOK(Blend, (PPCRegister& part)) { part.f64 = 1 - std::pow(1 - part.f64, g_steps.load()); }
REX_MIDASM_AT(Blend, 0x82468E30, after, f31);  // A menu cursor.
REX_MIDASM_AT(Blend, 0x82598540, after, f0);   // The lines of a HUD graph.
REX_MIDASM_AT(Blend, 0x82660E58, after, f13);  // The size of a menu item.
REX_MIDASM_AT(Blend, 0x8279F85C, after, f13);  // The loss of speed above the limit, in the air
REX_MIDASM_AT(Blend, 0x8279F89C, after, f13);  // and on the ground.
REX_MIDASM_AT(Blend, 0x827B2430, after, f0);   // A flash. See FlashShrink.
REX_MIDASM_AT(Blend, 0x827CD3EC, after, f10);  // The smoothed movement of the AC.
REX_MIDASM_AT(Blend, 0x827D662C, after, f0);   // The lean of the AC, new part.
REX_MIDASM_AT(Blend, 0x829887E4, after, f11);  // The height of the feet.
REX_MIDASM_AT(Blend, 0x829B8154, after, f13);  // The height of the camera.

// An amount that is added in each frame.
REX_MIDASM_HOOK(PerFrame, (PPCRegister& amount)) { amount.f64 *= g_steps; }
REX_MIDASM_AT(PerFrame, 0x824B7488, after, f0);   // Long texts that scroll, such as the credits: up
REX_MIDASM_AT(PerFrame, 0x824B75B4, after, f0);   // and down.
REX_MIDASM_AT(PerFrame, 0x824E0728, after, f27);  // The AC in the garage, turned with the stick.
REX_MIDASM_AT(PerFrame, 0x824E1A28, after, f13);  // The camera of the garage.
REX_MIDASM_AT(PerFrame, 0x825F3C84, after, f0);   // The movement of a HUD layer.
REX_MIDASM_AT(PerFrame, 0x8281631C, after, f0);   // The turn of an effect.
REX_MIDASM_AT(PerFrame, 0x82834784, after, f13);  // The time that hit targets stay on a list.
REX_MIDASM_AT(PerFrame, 0x82987DA4, after, f0);   // The lean of the AC in a turn.
REX_MIDASM_AT(PerFrame, 0x829B7380, after, f13);  // The camera shake, one line per axis.
REX_MIDASM_AT(PerFrame, 0x829B7390, after, f10);
REX_MIDASM_AT(PerFrame, 0x829B73A0, after, f7);

// An amount for the time of the frame that changes a whole number, which drops the fraction in each
// frame. Smaller amounts would lose more, or all of it. So the frames in which a frame of the console
// ends get its whole amount, and the others get none.
REX_MIDASM_HOOK(WholeAmount, (PPCRegister& amount)) { amount.f64 *= g_ticks / g_steps; }
REX_MIDASM_AT(WholeAmount, 0x824573EC, after, f0);  // Three things in menus that blink.
REX_MIDASM_AT(WholeAmount, 0x824CDCE0, after, f0);
REX_MIDASM_AT(WholeAmount, 0x824CDD34, after, f0);
REX_MIDASM_AT(WholeAmount, 0x825DEB7C, after, f0);
REX_MIDASM_AT(WholeAmount, 0x826D25CC, after, f8);  // A decal that is moved with the stick
REX_MIDASM_AT(WholeAmount, 0x826D25F4, after, f0);  // and turned.
REX_MIDASM_AT(WholeAmount, 0x82810870, before, f1);  // What a weapon has left. It warns at 50, 30 and 10%.

// Acceleration, taken as the change of speed since the last frame.
REX_MIDASM_HOOK(PerFrameChange, (PPCRegister& change)) { change.f64 /= g_steps; }
REX_MIDASM_AT(PerFrameChange, 0x827AB9C8, after, f11);

// The smoothed speed of a moving sound: 0.1 of the way to the target, divided by 60.
REX_MIDASM_HOOK(SoundSpeed, (PPCRegister& part)) {
  part.f64 = (1 - std::pow(1 - part.f64 * 60, g_steps.load())) / 60;
}
REX_MIDASM_AT(SoundSpeed, 0x82822D84, after, f12);

// The recoil of the AC: a shot adds to the speed, and each frame adds the speed to the angle and
// keeps 0.1 of it. Here the shot counts for a frame of the console, and the angle gets the part of
// the speed that the frame stands for.
REX_MIDASM_HOOK(RecoilShot, (PPCRegister& seconds)) {
  if (Unlocked()) seconds.f64 = ConsoleFrame();
}
REX_MIDASM_AT(RecoilShot, 0x827D4C28, before, f1);
REX_MIDASM_HOOK(RecoilAngle, (PPCRegister& speed)) {
  speed.f64 *= (1 - std::pow(0.1, g_steps.load())) / 0.9;
}
REX_MIDASM_AT(RecoilAngle, 0x827D4C2C, after, f12);

// A flash that shrinks by 0.3 of what is left of it after it faded by 0.35.
REX_MIDASM_HOOK(FlashShrink, (PPCRegister& part)) {
  const double left = std::pow(1 - 0.35, g_steps.load());
  if (Unlocked()) part.f64 = 0.3 * 0.65 / 0.35 * (1 - left) / left;
}
REX_MIDASM_AT(FlashShrink, 0x827B2438, after, f13);

// How long a held button waits before it repeats, and between repeats. A count of n takes n + 1 frames.
REX_MIDASM_HOOK(MenuRepeat, (PPCRegister& frames)) { frames.s64 = Frames(frames.s32 + 1) - 1; }
REX_MIDASM_AT(MenuRepeat, 0x822F398C, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x822F39A8, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x822F39F0, after, r10);
REX_MIDASM_AT(MenuRepeat, 0x822F3A0C, after, r10);

// Whether something happened in the last 5 frames.
REX_MIDASM_HOOK(LastFrames, (PPCRegister& frame)) { frame.s64 += 5 - Frames(5); }
REX_MIDASM_AT(LastFrames, 0x8298E6D0, after, r11);

// Counters that go down by 1 in each frame, for example until a unit decides again what to do.
REX_MIDASM_HOOK(Countdown, (PPCRegister& count)) { count.s64 += 1 - g_ticks; }
REX_MIDASM_AT(Countdown, 0x82711F9C, after, r11);
REX_MIDASM_AT(Countdown, 0x827A2600, after, r11);
REX_MIDASM_AT(Countdown, 0x827DECF8, after, r11);
REX_MIDASM_AT(Countdown, 0x8284DC04, after, r11);
REX_MIDASM_AT(Countdown, 0x8285D784, after, r11);  // An enemy decides again.
REX_MIDASM_AT(Countdown, 0x82867A24, after, r11);
REX_MIDASM_AT(Countdown, 0x82A3E94C, after, r11);
REX_MIDASM_AT(Countdown, 0x82A7C088, after, r11);  // The search for a path.

// How many frames a movie waits for its next picture before it ends.
REX_MIDASM_HOOK(CountUp, (PPCRegister& count)) { count.s64 += g_ticks - 1; }
REX_MIDASM_AT(CountUp, 0x822EA290, after, r11);

// The time until a weapon can fire again. The console fires in the second frame that starts after
// the time has passed, so the time is in effect rounded up to whole frames, plus one.
REX_MIDASM_HOOK(FireInterval, (PPCRegister& seconds)) {
  if (!Unlocked()) return;
  const double frame = ConsoleFrame();
  // Half a frame less than the wanted time, so that rounding cannot add a frame.
  seconds.f64 = (std::ceil(seconds.f64 / frame) + 1 - g_average_steps * 1.5) * frame;
}
REX_MIDASM_AT(FireInterval, 0x829424A0, after, f0);  // After the last shot of a burst.
REX_MIDASM_AT(FireInterval, 0x829424B0, after, f0);  // In a burst.

// The part of that time that has passed. It must not be below 0.
REX_MIDASM_HOOK(FireProgress, (PPCRegister& part)) { part.f64 = std::max(part.f64, 0.0); }
REX_MIDASM_AT(FireProgress, 0x8294253C, after, f1);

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
REX_HOOK_RAW(sub_82797B00) {
  const uint32_t ac = ctx.r3.u32;
  __imp__sub_82797B00(ctx, base);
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
