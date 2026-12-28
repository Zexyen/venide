// Pictures wider than 16:9 in missions. The game still renders 1280x720 (times the resolution
// scale), and the presenter stretches that to the chosen shape. So in a mission everything is drawn
// narrower by the same factor: the 3D view by a wider projection, which shows more at the sides,
// and the 2D layer by a wider range of x, which keeps it in the middle. Menus and movies stay 16:9.

#include "wide_screen.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>
#include <rex/types.h>

#include "game.h"

namespace {

struct Settings final : rex::SettingOwner {
  Settings() : SettingOwner("acv") {}
  REX_SETTING(std::string, aspect_ratio, "16:9", "Shape of the picture as W:H, 16:9 or wider");
};

Settings& GetSettings() {
  static Settings settings;
  return settings;
}

constexpr double kGameAspect = 16.0 / 9;

// Target picture shape from acv.aspect_ratio.
std::mutex g_aspect_mutex;
std::string g_target_aspect;
std::atomic<double> g_target_wider = 1;
std::atomic<uint64_t> g_aspect_gen = 0;

// Effective stretch for the frame being drawn, 1 for 16:9.
std::atomic<double> g_wider = 1;

// Whether the 16:9 menu bezel (FrontFilterDialog) is shown, and whether IngameWorldImpl::Draw
// drew a mission world since the last frame started.
std::atomic<bool> g_menu_cover = false;
std::atomic<bool> g_mission_drawn = false;

// Picture state latched at FrameBegin for FramePresent.
std::atomic<bool> g_frame_wide = false;
std::atomic<uint64_t> g_frame_gen = 0;

bool IsGameAspect(double aspect) { return std::abs(aspect - kGameAspect) < 0.001; }

}  // namespace

REX_EXTERN(__imp__DrawVertices);
REX_EXTERN(__imp__PlaceOnScreen);
REX_EXTERN(__imp__DrawImage);
REX_EXTERN(__imp__SetFlatRect);

rex::Result<void> wide_screen::Register(rex::SettingsRegistry& settings) {
  REX_TRY_VOID(settings.Register(GetSettings()));
  static const auto watch = GetSettings().aspect_ratio.Bind([](const std::string& text) {
    unsigned width = 0, height = 0;
    const bool valid = std::sscanf(text.c_str(), "%u:%u", &width, &height) == 2 && height > 0 &&
                       width * 9 > height * 16 && width <= height * 4;
    std::lock_guard lock(g_aspect_mutex);
    g_target_aspect = valid ? text : "";
    g_target_wider.store(valid ? width / (height * kGameAspect) : 1, std::memory_order_relaxed);
    g_aspect_gen.fetch_add(1, std::memory_order_release);
  });
  return rex::Ok();
}

// The aspect of a camera, for its projection and for what is outside of the view.
REX_MIDASM_HOOK(CameraAspect, (PPCRegister& aspect)) {
  if (IsGameAspect(aspect.f64)) aspect.f64 *= g_wider;
}

// D3DXMatrixOrthoOffCenterLH(matrix, left, right, bottom, top, near, far). The 2D layer is 1280x720.
REX_MIDASM_HOOK(FlatRange, (PPCRegister& left, PPCRegister& right)) {
  if (left.f64 != 0 || right.f64 != 1280) return;
  const double half = 640 * g_wider.load(std::memory_order_relaxed);
  left.f64 = 640 - half;
  right.f64 = 640 + half;
}

// Menus build the same mapping from half the size of the target: the first use of the half width is
// the scale, the second is the middle, which stays.
REX_MIDASM_HOOK(MenuScale, (PPCRegister& half_width)) {
  if (half_width.f64 == 640) half_width.f64 *= g_wider;
}
REX_MIDASM_HOOK(MenuMiddle, (PPCRegister& half_width)) {
  if (half_width.f64 == 640 * g_wider) half_width.f64 = 640;
}

// The rectangle of a 2D primitive, from r5 to r4. One that covers the whole width is a background or
// a fade, so it has to cover the wider picture too.
REX_HOOK_RAW(SetFlatRect) {
  const uint32_t rect = ctx.r4.u32;
  __imp__SetFlatRect(ctx, base);
  auto* x = reinterpret_cast<rex::be_f32*>(base + rect);  // Left, top, right, bottom.
  if (x[0] > 0 || x[2] < 1280) return;
  const double wider = g_wider.load(std::memory_order_relaxed);
  x[0] = std::min<float>(x[0], float(640 - 640 * wider));
  x[2] = std::max<float>(x[2], float(640 + 640 * wider));
}

// The place of a point of the world on the 1280x720 screen, from r5 to r4. Markers draw it in the
// narrowed 2D layer, so it has to be further out by the same factor.
REX_HOOK_RAW(PlaceOnScreen) {
  const uint32_t screen = ctx.r3.u32, point = ctx.r4.u32;
  const bool flare = std::ranges::contains(game::kFlares, uint32_t(ctx.lr));
  __imp__PlaceOnScreen(ctx, base);
  if (flare || !ctx.r3.u32) return;
  const auto* rect = reinterpret_cast<const rex::be_i32*>(base + screen);
  auto& x = *reinterpret_cast<rex::be_f32*>(base + point);
  const double middle = (rect[2] - rect[0]) / 2.0;
  x = float(middle + (x - middle) * g_wider);
}
// The same for the marker that has its own copy of that code.
REX_MIDASM_HOOK(MarkerPlace, (PPCRegister& x)) { x.f64 = 640 + (x.f64 - 640) * g_wider; }

// Draws an image from r4. r5 has two corners, each with its place on the screen and in the image. A
// movie that fills the screen keeps its shape in the middle.
REX_HOOK_RAW(DrawImage) {
  const double wider = g_wider.load(std::memory_order_relaxed);
  if (wider > 1 && std::ranges::contains(game::kMovies, uint32_t(ctx.lr))) {
    auto* x = reinterpret_cast<rex::be_f32*>(base + ctx.r5.u32);
    const double half = x[4] / 2.0;
    x[0] = float(half - half / wider);
    x[4] = float(half + half / wider);
  }
  __imp__DrawImage(ctx, base);
}

// Draws the vertices in r6. The opening cinematic is a rectangle from -1 to 1, whatever the
// projection, with 20 bytes for each of its 4 corners. It keeps its shape too.
REX_HOOK_RAW(DrawVertices) {
  const double wider = g_wider.load(std::memory_order_relaxed);
  if (wider > 1 && ctx.lr == game::kOpening) {
    auto* x = rex::memory::GuestMembase(base).TranslateVirtual<rex::be_f32*>(ctx.r6.u32);
    for (int corner = 0; corner < 4; ++corner, x += 5) *x = std::copysign(float(1 / wider), float(*x));
  }
  __imp__DrawVertices(ctx, base);
}

// FrontFilterDialog::SetVisible(this, mode). Nonzero shows the 16:9 menu bezel.
REX_MIDASM_HOOK(MenuCover, (PPCRegister& mode)) {
  g_menu_cover.store(mode.u32 != 0, std::memory_order_release);
}

// IngameWorldImpl::Draw, after checking that a mission world is loaded.
REX_MIDASM_HOOK(MissionDraw, ()) {
  g_mission_drawn.store(true, std::memory_order_release);
}

// Start of a rendered frame. Latch one picture shape for the whole frame.
REX_MIDASM_HOOK(FrameBegin, ()) {
  const bool in_mission = g_mission_drawn.exchange(false, std::memory_order_acq_rel);
  const bool wide = in_mission && !g_menu_cover.load(std::memory_order_acquire);
  const uint64_t gen = g_aspect_gen.load(std::memory_order_acquire);
  const double wider = wide ? g_target_wider.load(std::memory_order_relaxed) : 1.0;
  g_wider.store(wider, std::memory_order_relaxed);
  g_frame_gen.store(gen, std::memory_order_relaxed);
  g_frame_wide.store(wider > 1.0, std::memory_order_release);
}

// Present of the finished frame. Update present_aspect only when the mode or setting changes.
REX_MIDASM_HOOK(FramePresent, ()) {
  static std::mutex mutex;
  static std::atomic<bool> applied_wide = false;
  static std::atomic<uint64_t> applied_gen = 0;
  const bool wide = g_frame_wide.load(std::memory_order_acquire);
  const uint64_t gen = g_frame_gen.load(std::memory_order_acquire);
  if (wide == applied_wide.load(std::memory_order_relaxed) &&
      (!wide || gen == applied_gen.load(std::memory_order_relaxed))) {
    return;
  }
  std::lock_guard lock(mutex);
  if (wide == applied_wide.load(std::memory_order_relaxed) &&
      (!wide || gen == applied_gen.load(std::memory_order_relaxed))) {
    return;
  }
  std::string aspect;
  if (wide) {
    std::lock_guard aspect_lock(g_aspect_mutex);
    aspect = g_target_aspect;
  }
  (void)REX_SETTINGS().SetText(rex::SettingLayer::kTitle, "gpu.xenos.present_aspect", aspect);
  applied_gen.store(gen, std::memory_order_relaxed);
  applied_wide.store(wide, std::memory_order_release);
}

#include "wide_screen_sites.h"
