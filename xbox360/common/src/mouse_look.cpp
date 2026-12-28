// The mouse turns the AC and its view directly, by an angle for each step of the mouse, so it has no
// deadzone, acceleration or turn speed of a stick. The turn speed of the AC still limits the stick.

#include "mouse_look.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <utility>

#include <rex/hid/input_system.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "game.h"

namespace {

struct Settings final : rex::SettingOwner {
  Settings() : SettingOwner("acv") {}
  REX_SETTING(bool, mouse_look, true, "The mouse turns the view in a mission");
  REX_SETTING(rex::f64, mouse_speed, 1.0, "How far the mouse turns the view", rex::Range{0.05, 10.0});
  REX_SETTING(bool, mouse_invert_y, false, "Moving the mouse up looks down");
};

Settings& GetSettings() {
  static Settings settings;
  return settings;
}

using Clock = std::chrono::steady_clock;

constexpr double kRadiansPerStep = 0.0022;

// When the view of the player was last updated.
std::atomic<Clock::time_point> g_looked = Clock::time_point{};
// When the mouse last turned it, and the guest address of the movement of the player's AC.
std::atomic<Clock::time_point> g_turned = Clock::time_point{};
std::atomic<uint32_t> g_mover = 0;
// Turns that wait for the next update, in radians. Right and up are positive.
std::atomic<double> g_yaw = 0, g_pitch = 0;

rex::be_f32& At(uint8_t* base, uint32_t address) { return *reinterpret_cast<rex::be_f32*>(base + address); }
uint32_t Word(const uint8_t* base, uint32_t address) {
  return *reinterpret_cast<const rex::be_u32*>(base + address);
}

// hid.mnk_mouse turns the mouse into a stick, and both at once would turn twice.
bool IsOn(rex::hid::IInputSystem& input) {
  return GetSettings().mouse_look.Get() && !input.GetSettings().mnk_mouse.Get();
}

bool PlaysNow() { return Clock::now() - g_looked.load() < std::chrono::milliseconds(500); }
bool MouseTurns() { return Clock::now() - g_turned.load() < std::chrono::milliseconds(100); }

void ReadMouse() {
  rex::hid::IInputSystem* input = REX_INPUT();
  if (!input || !IsOn(*input)) return;
  const auto motion = input->TakeMotion();
  if (motion.dx != 0 || motion.dy != 0) g_turned = Clock::now();
  const double scale = kRadiansPerStep * GetSettings().mouse_speed.Get();
  g_yaw = g_yaw + motion.dx * scale;
  g_pitch = g_pitch + motion.dy * (GetSettings().mouse_invert_y.Get() ? scale : -scale);
}

}  // namespace

REX_EXTERN(__imp__UpdateMovement);
REX_EXTERN(__imp__UpdateViewAngle);
REX_EXTERN(__imp__UpdateAc);
REX_EXTERN(__imp__UpdateScopeAngle);
REX_EXTERN(__imp__UpdateFollowCamera);
REX_EXTERN(__imp__UpdateSight);

rex::Result<void> mouse_look::Register(rex::SettingsRegistry& settings) {
  REX_TRY_VOID(settings.Register(GetSettings()));
  // The keyboard adds to the first controller, both work at the same time. The README lists what
  // the game does with each button.
  static constexpr std::pair<const char*, const char*> kDefaults[] = {
      {"hid.mnk_mode", "true"},
      {"hid.keybind_lstick_up", "W"},
      {"hid.keybind_lstick_down", "S"},
      {"hid.keybind_lstick_left", "A"},
      {"hid.keybind_lstick_right", "D"},
      {"hid.keybind_rstick_up", "I"},
      {"hid.keybind_rstick_down", "K"},
      {"hid.keybind_rstick_left", "J"},
      {"hid.keybind_rstick_right", "L"},
      {"hid.keybind_dpad_up", "Up"},
      {"hid.keybind_dpad_down", "Down"},
      {"hid.keybind_dpad_left", "Left"},
      {"hid.keybind_dpad_right", "Right"},
      {"hid.keybind_right_trigger", "LMB"},
      {"hid.keybind_left_trigger", "RMB"},
      {"hid.keybind_left_shoulder", "Q"},
      {"hid.keybind_right_shoulder", "E"},
      {"hid.keybind_a", "Space,Return"},
      {"hid.keybind_b", "R,Backspace"},
      {"hid.keybind_x", "LShift"},
      {"hid.keybind_y", "F"},
      {"hid.keybind_lstick_press", "LCtrl"},
      {"hid.keybind_rstick_press", "V,MMB"},
      {"hid.keybind_back", "Tab"},
      {"hid.keybind_start", "Escape"},
  };
  for (const auto& [name, value] : kDefaults) {
    REX_TRY_VOID(settings.SetText(rex::SettingLayer::kTitle, name, value));
  }
  return rex::Ok();
}

void mouse_look::Update(bool panel_open) {
  rex::hid::IInputSystem* input = REX_INPUT();
  if (!input) return;
  static std::atomic<bool> held = false;
  const bool hold = IsOn(*input) && !panel_open && PlaysNow();
  if (held.exchange(hold) != hold) {
    input->SetPointerMode(hold ? rex::PointerMode::kLocked : rex::PointerMode::kFree);
  }
  if (!hold) {
    (void)input->TakeMotion();
    g_yaw = g_pitch = 0;
  }
}

namespace {
// The AC that updates now on this thread is the player's.
thread_local bool t_player = false;
// The player looks through the scope of a sniper cannon.
std::atomic<bool> g_scope = false;

bool LooksNow(bool scope) {
  if (!t_player) return false;
  g_scope = scope;
  g_looked = Clock::now();
  ReadMouse();
  return true;
}
}  // namespace

// Update of one AC. The three updates below run inside of it.
REX_HOOK_RAW(UpdateAc) {
  // What works the AC. Two classes read a controller, the others are for the AI.
  const uint32_t worker = Word(base, ctx.r3.u32 + game::kAcWorker), type = worker ? Word(base, worker) : 0;
  t_player = std::ranges::contains(game::kPlayerWorkers, type);
  __imp__UpdateAc(ctx, base);
  t_player = false;
}

// AcCameraAngleCtrl::Update(this, ac, seconds).
REX_HOOK_RAW(UpdateViewAngle) {
  const uint32_t view = ctx.r3.u32;
  __imp__UpdateViewAngle(ctx, base);
  if (!LooksNow(false)) return;
  const double turn = g_pitch.exchange(0);
  if (turn == 0) return;
  auto& pitch = At(base, view + game::kPitch);
  const float highest = At(base, view + game::kPitchHighest), lowest = At(base, view + game::kPitchLowest);
  pitch = std::max(lowest, std::min(highest, float(pitch + turn)));
  At(base, view + game::kPitchSpeed) = 0;  // The momentum of the stick.
  At(base, view + game::kPitchReturns) = 0;  // The return to level.
}

// SnipeCameraAngleCtrl::Update(this, ac, seconds). It turns the view, not the AC.
REX_HOOK_RAW(UpdateScopeAngle) {
  const uint32_t view = ctx.r3.u32;
  if (LooksNow(true)) {
    // The update keeps both within the limits of the cannon.
    At(base, view + 24) = float(At(base, view + 24) + g_yaw.exchange(0));
    At(base, view + 28) = float(At(base, view + 28) + g_pitch.exchange(0));
  }
  __imp__UpdateScopeAngle(ctx, base);
}

// AcMoveController::Update(result, this). It turns the AC by a yaw for each 1/60 s.
REX_HOOK_RAW(UpdateMovement) {
  const uint32_t mover = ctx.r4.u32;
  const float seconds = At(base, mover + 492);
  if (t_player) g_mover = mover;
  if (!t_player || g_scope || seconds <= 0) return __imp__UpdateMovement(ctx, base);
  // The update sets the yaw back to 0 when it is done.
  At(base, mover + 460) = float(At(base, mover + 460) + g_yaw.exchange(0) / (seconds * 60));
  __imp__UpdateMovement(ctx, base);
}

// Update(this, seconds, wanted) of the camera that follows the AC. The camera goes after the wanted
// place a little late, which hides the AC and its sight when the mouse turns the view fast. While
// the mouse turns it, move the camera along with every change that is not a movement of the AC.
REX_HOOK_RAW(UpdateFollowCamera) {
  static uint32_t last_mover = 0;  // Only the main thread runs this.
  static float last_place[3] = {};
  const uint32_t camera = ctx.r3.u32, wanted = ctx.r5.u32;
  // Outside of a mission the address is stale.
  const uint32_t mover = PlaysNow() ? g_mover.load() : 0;
  if (mover) {
    const bool turns = mover == last_mover && Word(base, camera + 96) != 0 && MouseTurns();
    for (uint32_t axis = 0; axis < 3; ++axis) {
      const float place = At(base, mover + 560 + axis * 4), moved = place - last_place[axis];
      last_place[axis] = place;
      if (!turns) continue;
      // The place of the camera, then the point that it looks at, both now and as last wanted.
      for (const uint32_t point : {0u, 16u}) {
        auto& now = At(base, camera + 32 + point + axis * 4);
        auto& before = At(base, camera + 64 + point + axis * 4);
        const float change = At(base, wanted + point + axis * 4) - before - moved;
        now = now + change;
        before = before + change;
      }
    }
  }
  last_mover = mover;
  __imp__UpdateFollowCamera(ctx, base);
}

// Update(this, ac, seconds) of the sight of an AC. The sight is drawn where the AC is now, but the
// camera of the same frame still follows the AC of the frame before, so the sight is ahead by one turn.
// With a stick that's a steady offset. The steps of a mouse differ in each frame, which made the sight
// jump around, so while the mouse turns the AC draw the sight from the frame before too.
REX_HOOK_RAW(UpdateSight) {
  using Place = std::array<uint8_t, 48>;
  static uint32_t last_sight = 0;  // Only the AC of the player gets to these.
  static Place last_place = {};
  const uint32_t owner = ctx.r3.u32;
  __imp__UpdateSight(ctx, base);
  if (!t_player) return;
  const uint32_t sight = Word(base, owner + 200);
  Place place;
  std::memcpy(place.data(), base + sight + 2352, place.size());
  // The scope of a sniper cannon turns the view and not the AC.
  if (sight == last_sight && !g_scope && MouseTurns()) {
    std::memcpy(base + sight + 2352, last_place.data(), last_place.size());
  }
  last_place = place;
  last_sight = sight;
}
