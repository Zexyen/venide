#pragma once
/*
 * Venide Mouse & Keyboard input subsystem (Armored Core V & Verdict Day).
 *
 * Translates host keyboard & mouse button input into PS3 DualShock 3
 * (cellPad port 0) merged seamlessly with physical gamepads, provides direct
 * radian mouse camera deltas for per-game native camera hooks (without
 * emulating the right analog stick), manages pointer capture, prevents Escape
 * from hard-killing the RSX window, and forwards USB HID key events to cellKb.
 */
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

/* Call once during startup BEFORE cellPadInit() runs.
 * Loads pc_settings.ini + environment overrides and disables ps3recomp's
 * legacy hardcoded keyboard fallback so Venide handles all KB+M input. */
void venide_input_init(void);

/* Call from the frame_clock thread right after rsx_backend_init() succeeds.
 * Installs the SDL2 event filter (Linux) or Win32 WndProc hook (Windows). */
void venide_input_attach_window(const char* base_title);

/* Call once per frame_clock iteration right after rsx_backend_pump().
 * Applies pending mouse capture / relative-mode changes on the window thread. */
void venide_input_frame_tick(void);

/* Returns non-zero if keyboard+mouse -> cellPad translation is enabled. */
int venide_input_is_enabled(void);

/* Merge keyboard + mouse button state into a freshly populated guest
 * CellPadData struct at guest effective address `data_ea` (called when
 * port_no == 0 and len > 0). Preserves physical controller input when a
 * gamepad is active; mouse motion does NOT emulate the right analog stick. */
void venide_input_merge_pad(uint32_t data_ea, int32_t len);

/* Consume accumulated native mouse camera yaw delta in radians.
 * Right-handed +Y-up convention: mouse right (dx > 0) produces negative yaw
 * (clockwise turn right), flipped when mouse_invert_x is enabled.
 * Returns 1 and writes *out_dyaw_rad when a non-zero delta was consumed. */
int venide_input_consume_mouse_yaw(float* out_dyaw_rad);

/* Consume accumulated native mouse camera pitch delta in radians.
 * Right-handed -Z-forward convention: mouse up (dy < 0) produces positive
 * pitch (look up), flipped when mouse_invert_y is enabled.
 * Returns 1 and writes *out_dpitch_rad when a non-zero delta was consumed. */
int venide_input_consume_mouse_pitch(float* out_dpitch_rad);

/* Flush any queued USB HID key events into cellKb_keyEvent() before serving
 * cellKbRead() / cellKbGetData(). */
void venide_input_flush_kb(void);

#ifdef __cplusplus
}
#endif
