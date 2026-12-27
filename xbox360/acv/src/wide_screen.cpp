// Pictures wider than 16:9. The game still renders 1280x720 (times the resolution scale), and the
// presenter stretches that to the chosen shape. So everything is drawn narrower by the same factor:
// the 3D view by a wider projection, which shows more at the sides, and the 2D layer by a wider
// range of x, which keeps it in the middle. The addresses are those of Title Update 3.

#include "wide_screen.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>

#include <rex/memory/mapped_ptr.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/settings_registry.h>
#include <rex/types.h>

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

// How much wider than 16:9 the picture is, 1 for 16:9.
std::atomic<double> g_wider = 1;

bool IsGameAspect(double aspect) { return std::abs(aspect - kGameAspect) < 0.001; }

}  // namespace

REX_EXTERN(__imp__sub_822B3B50);
REX_EXTERN(__imp__sub_822B47C0);
REX_EXTERN(__imp__sub_8230D1A8);
REX_EXTERN(__imp__sub_8243CE30);

rex::Result<void> wide_screen::Register(rex::SettingsRegistry& settings) {
  REX_TRY_VOID(settings.Register(GetSettings()));
  static const auto watch = GetSettings().aspect_ratio.Bind([&settings](const std::string& text) {
    unsigned width = 0, height = 0;
    const bool valid = std::sscanf(text.c_str(), "%u:%u", &width, &height) == 2 && height > 0 &&
                       width * 9 > height * 16 && width <= height * 4;
    g_wider = valid ? width / (height * kGameAspect) : 1;
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.xenos.present_aspect", valid ? text : "");
  });
  return rex::Ok();
}

// The aspect of a camera, for its projection and for what is outside of the view.
REX_MIDASM_HOOK(CameraAspect, (PPCRegister& aspect)) {
  if (IsGameAspect(aspect.f64)) aspect.f64 *= g_wider;
}
REX_MIDASM_AT(CameraAspect, 0x82303F1C, after, f8);
REX_MIDASM_AT(CameraAspect, 0x82304CF8, after, f5);
// D3DXMatrixPerspectiveFovLH(matrix, fov, aspect, near, far), for 3D parts of the HUD and menus.
REX_MIDASM_AT(CameraAspect, 0x82BE5040, before, f2);

// D3DXMatrixOrthoOffCenterLH(matrix, left, right, bottom, top, near, far). The 2D layer is 1280x720.
REX_MIDASM_HOOK(FlatRange, (PPCRegister& left, PPCRegister& right)) {
  if (left.f64 != 0 || right.f64 != 1280) return;
  const double half = 640 * g_wider;
  left.f64 = 640 - half;
  right.f64 = 640 + half;
}
REX_MIDASM_AT(FlatRange, 0x82BE5380, before, f1, f2);

// Menus build the same mapping from half the size of the target: the first use of the half width is
// the scale, the second is the middle, which stays.
REX_MIDASM_HOOK(MenuScale, (PPCRegister& half_width)) {
  if (half_width.f64 == 640) half_width.f64 *= g_wider;
}
REX_MIDASM_AT(MenuScale, 0x8243DDB8, before, f6);
REX_MIDASM_HOOK(MenuMiddle, (PPCRegister& half_width)) {
  if (half_width.f64 == 640 * g_wider) half_width.f64 = 640;
}
REX_MIDASM_AT(MenuMiddle, 0x8243DDBC, before, f6);

// The rectangle of a 2D primitive, from r5 to r4. One that covers the whole width is a background or
// a fade, so it has to cover the wider picture too.
REX_HOOK_RAW(sub_8243CE30) {
  const uint32_t rect = ctx.r4.u32;
  __imp__sub_8243CE30(ctx, base);
  auto* x = reinterpret_cast<rex::be_f32*>(base + rect);  // Left, top, right, bottom.
  if (x[0] > 0 || x[2] < 1280) return;
  x[0] = std::min<float>(x[0], float(640 - 640 * g_wider));
  x[2] = std::max<float>(x[2], float(640 + 640 * g_wider));
}

// The place of a point of the world on the 1280x720 screen, from r5 to r4. Markers draw it in the
// narrowed 2D layer, so it has to be further out by the same factor.
REX_HOOK_RAW(sub_822B47C0) {
  const uint32_t screen = ctx.r3.u32, point = ctx.r4.u32;
  // The two lens flares turn it back into a place in the 3D view.
  const bool flare = ctx.lr == 0x82559B1C || ctx.lr == 0x8255FEA4;
  __imp__sub_822B47C0(ctx, base);
  if (flare || !ctx.r3.u32) return;
  const auto* rect = reinterpret_cast<const rex::be_i32*>(base + screen);
  auto& x = *reinterpret_cast<rex::be_f32*>(base + point);
  const double middle = (rect[2] - rect[0]) / 2.0;
  x = float(middle + (x - middle) * g_wider);
}
// The same for the marker that has its own copy of that code.
REX_MIDASM_HOOK(MarkerPlace, (PPCRegister& x)) { x.f64 = 640 + (x.f64 - 640) * g_wider; }
REX_MIDASM_AT(MarkerPlace, 0x829384B4, after, f7);

// Draws an image, from r4 to the rectangle in r5: left, top, right, bottom. A movie that fills the
// screen keeps its shape in the middle.
REX_HOOK_RAW(sub_8230D1A8) {
  if (ctx.lr == 0x826372C0 || ctx.lr == 0x826C5260) {
    auto* x = reinterpret_cast<rex::be_f32*>(base + ctx.r5.u32);
    const double half = x[2] / 2.0;
    x[0] = float(half - half / g_wider);
    x[2] = float(half + half / g_wider);
  }
  __imp__sub_8230D1A8(ctx, base);
}

// Draws the vertices in r6. The opening cinematic is a rectangle from -1 to 1, whatever the
// projection, with 20 bytes for each of its 4 corners. It keeps its shape too.
REX_HOOK_RAW(sub_822B3B50) {
  if (ctx.lr == 0x822EAEF8) {
    auto* x = rex::memory::GuestMembase(base).TranslateVirtual<rex::be_f32*>(ctx.r6.u32);
    for (int corner = 0; corner < 4; ++corner, x += 5) *x = std::copysign(float(1 / g_wider), float(*x));
  }
  __imp__sub_822B3B50(ctx, base);
}
