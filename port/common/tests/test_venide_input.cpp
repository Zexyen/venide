/*
 * Unit tests for Venide Mouse & Keyboard input subsystem (port/common/venide_input.cpp).
 *
 * Compiles standalone against SDL2 headers (with fake SDL stubs so it runs
 * headless without a display server):
 *   c++ -std=c++20 -DVENIDE_INPUT_TESTING -I port/common -I /usr/include/SDL2 \
 *       -I engine/include -I engine/libs/video -I engine/libs/font \
 *       port/common/tests/test_venide_input.cpp -o /tmp/test_venide_input && /tmp/test_venide_input
 */
#ifndef VENIDE_INPUT_TESTING
#define VENIDE_INPUT_TESTING
#endif
#define PS3RECOMP_RSX_VULKAN 1       /* the overlay goes to the fake below */
#define STB_TRUETYPE_IMPLEMENTATION
#include "../venide_input.cpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

/* Mock guest VM and cellKb sink */
static uint8_t s_guest_mem[0x10000];
uint8_t* vm_base = s_guest_mem;

static std::vector<std::pair<uint16_t, int>> s_kb_received;
extern "C" void cellKb_keyEvent(uint32_t port, uint16_t keycode, int pressed)
{
    assert(port == 0);
    s_kb_received.push_back({ keycode, pressed });
}

#if defined(VENIDE_INPUT_SDL2)
/* Minimal fake SDL2 symbols so the test runs completely headless */
static SDL_EventFilter s_installed_filter = nullptr;
static void* s_installed_userdata = nullptr;
static SDL_bool s_rel_mode = SDL_FALSE;
static std::string s_win_title;
static std::vector<uint8_t> s_overlay; /* empty while hidden */

extern "C" {
void SDL_SetEventFilter(SDL_EventFilter filter, void* userdata)
{
    s_installed_filter = filter;
    s_installed_userdata = userdata;
}
SDL_Window* SDL_GetKeyboardFocus(void) { return reinterpret_cast<SDL_Window*>(0x1); }
SDL_Window* SDL_GetMouseFocus(void) { return reinterpret_cast<SDL_Window*>(0x1); }
SDL_Window* SDL_GetWindowFromID(Uint32) { return reinterpret_cast<SDL_Window*>(0x1); }
int SDL_SetRelativeMouseMode(SDL_bool enabled) { s_rel_mode = enabled; return 0; }
void SDL_SetWindowTitle(SDL_Window*, const char* title) { s_win_title = title ? title : ""; }
void rsx_vulkan_backend_set_overlay(const void* rgba)
{
    const auto* p = static_cast<const uint8_t*>(rgba);
    s_overlay.assign(p, p ? p + RSX_VK_OVERLAY_W * RSX_VK_OVERLAY_H * 4 : p);
}
}
#endif

static uint16_t rd_word(uint32_t ea, uint32_t offset)
{
    return guest_r16(ea + 4u + offset * 2u);
}

static void init_neutral_pad(uint32_t ea, int32_t len, uint16_t d1 = 0, uint16_t d2 = 0,
                             uint8_t lx = 128, uint8_t ly = 128,
                             uint8_t rx = 128, uint8_t ry = 128)
{
    std::memset(s_guest_mem + ea, 0, 256);
    s_guest_mem[ea + 0] = static_cast<uint8_t>((len >> 24) & 0xFF);
    s_guest_mem[ea + 1] = static_cast<uint8_t>((len >> 16) & 0xFF);
    s_guest_mem[ea + 2] = static_cast<uint8_t>((len >> 8) & 0xFF);
    s_guest_mem[ea + 3] = static_cast<uint8_t>(len & 0xFF);
    guest_w16(ea + 4u + kOffDigital1 * 2u, d1);
    guest_w16(ea + 4u + kOffDigital2 * 2u, d2);
    guest_w16(ea + 4u + kOffAnalogRightX * 2u, rx);
    guest_w16(ea + 4u + kOffAnalogRightY * 2u, ry);
    guest_w16(ea + 4u + kOffAnalogLeftX * 2u, lx);
    guest_w16(ea + 4u + kOffAnalogLeftY * 2u, ly);
}

static void test_config_and_key_names()
{
    assert(venide_input_test::parse_key_name("w", 0) == kCodeW);
    assert(venide_input_test::parse_key_name("MOUSE_LEFT", 0) == kCodeMouseLeft);
    assert(venide_input_test::parse_key_name("LMB", 0) == kCodeMouseLeft);
    assert(venide_input_test::parse_key_name("WHEEL_UP", 0) == kCodeWheelUp);
    assert(venide_input_test::parse_key_name("NONE", kCodeA) == kCodeNone);
    assert(venide_input_test::parse_key_name("UNKNOWN_GARBAGE", kCodeE) == kCodeE);
    assert(std::strcmp(venide_input_test::key_name_of(kCodeF8), "F8") == 0);

    std::map<std::string, std::string> ini = {
        { "keyboard_pad", "on" },
        { "mouse_look", "on" },
        { "mouse_capture", "always" },
        { "mouse_sensitivity", "150" },
        { "mouse_invert_y", "on" },
        { "bind_r2", "MOUSE_RIGHT" },
        { "bind_cross", "WHEEL_UP" },
    };
    venide_input_test::InputConfig cfg;
    venide_input_test::apply_config_map(cfg, ini);
    assert(cfg.enabled);
    assert(cfg.mouse_look);
    assert(cfg.capture_mode == venide_input_test::CaptureMode::Always);
    assert(cfg.sensitivity_pct == 150);
    assert(cfg.invert_y && !cfg.invert_x);
    assert(cfg.binds[ACT_R2] == kCodeMouseRight);
    assert(cfg.binds[ACT_CROSS] == kCodeWheelUp);
    assert(cfg.binds[ACT_MOVE_UP] == kCodeW); /* untouched default */
}

static void test_native_mouse_camera_math()
{
    venide_input_test::InputConfig cfg;
    venide_input_test::apply_config_map(cfg, {});
    float dyaw = 0.0f, dpitch = 0.0f;

    /* 1. Zero movement -> exact zero radians */
    venide_input_test::compute_mouse_camera_rad(0, 0, cfg, dyaw, dpitch);
    assert(dyaw == 0.0f && dpitch == 0.0f);

    /* 2. Right (+dx) -> negative yaw (clockwise +Y); Up (-dy) -> positive pitch */
    venide_input_test::compute_mouse_camera_rad(10, -20, cfg, dyaw, dpitch);
    assert(std::fabs(dyaw - (-10.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);
    assert(std::fabs(dpitch - (20.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);

    /* 3. Purely linear 1:1 scaling with no velocity clamp or deadzone boost */
    float dyaw1 = 0.0f, dpitch1 = 0.0f;
    float dyaw500 = 0.0f, dpitch500 = 0.0f;
    venide_input_test::compute_mouse_camera_rad(1, 1, cfg, dyaw1, dpitch1);
    venide_input_test::compute_mouse_camera_rad(500, 500, cfg, dyaw500, dpitch500);
    assert(std::fabs(dyaw500 - 500.0f * dyaw1) < 1e-5f);
    assert(std::fabs(dpitch500 - 500.0f * dpitch1) < 1e-5f);

    /* 4. Sensitivity scales linearly */
    cfg.sensitivity_pct = 200;
    venide_input_test::compute_mouse_camera_rad(10, -20, cfg, dyaw, dpitch);
    assert(std::fabs(dyaw - (-20.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);
    assert(std::fabs(dpitch - (40.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);

    /* 5. Invert X / Y flip their respective axis signs */
    cfg.sensitivity_pct = 100;
    cfg.invert_x = true;
    cfg.invert_y = true;
    venide_input_test::compute_mouse_camera_rad(10, -20, cfg, dyaw, dpitch);
    assert(dyaw > 0.0f && dpitch < 0.0f);

    /* 6. Disabling mouse_look produces zero radians */
    cfg.mouse_look = false;
    venide_input_test::compute_mouse_camera_rad(50, 50, cfg, dyaw, dpitch);
    assert(dyaw == 0.0f && dpitch == 0.0f);
}

static void test_capture_escape_and_merge()
{
    venide_input_test::apply_config_map(venide_input_test::g_cfg, {});
    venide_input_test::clear_all_inputs();
    venide_input_test::g_window_focused.store(true);
    venide_input_test::g_mouse_captured.store(false);
    venide_input_test::g_want_capture.store(false);

    venide_input_attach_window("Armored Core V");

#if defined(VENIDE_INPUT_SDL2)
    assert(s_installed_filter != nullptr);

    /* Click mode: first LMB locks mouse and swallows button press */
    SDL_Event ev{};
    ev.type = SDL_MOUSEBUTTONDOWN;
    ev.button.button = SDL_BUTTON_LEFT;
    assert(s_installed_filter(nullptr, &ev) == 1);
    venide_input_frame_tick();
    assert(s_rel_mode == SDL_TRUE);
    assert(venide_input_test::g_mouse_captured.load());
    assert(s_win_title.find("Mouse Locked") != std::string::npos);

    const uint32_t ea = 0x1000;
    init_neutral_pad(ea, 24);
    venide_input_merge_pad(ea, 24);
    assert((rd_word(ea, kOffDigital2) & (kPadR2 >> 8)) == 0); /* swallowed! */

    /* Release swallowed LMB, then click again -> fires R2 + PRESS_R2=255 */
    ev.type = SDL_MOUSEBUTTONUP;
    s_installed_filter(nullptr, &ev);
    ev.type = SDL_MOUSEBUTTONDOWN;
    s_installed_filter(nullptr, &ev);

    init_neutral_pad(ea, 24);
    venide_input_merge_pad(ea, 24);
    assert((rd_word(ea, kOffDigital2) & (kPadR2 >> 8)) != 0);
    assert(rd_word(ea, kOffPressR2) == 255);

    /* Mouse motion while captured does NOT emulate the right analog stick! */
    SDL_Event mev{};
    mev.type = SDL_MOUSEMOTION;
    mev.motion.xrel = 25;
    mev.motion.yrel = -10;
    s_installed_filter(nullptr, &mev);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert(rd_word(ea, kOffAnalogRightX) == 128);
    assert(rd_word(ea, kOffAnalogRightY) == 128);

    /* First native camera consume after idle/menus discards stale delta and
     * arms the consumer; subsequent deltas are delivered in radians per axis. */
    float dyaw = 0.0f, dpitch = 0.0f;
    assert(venide_input_consume_mouse_yaw(&dyaw) == 0 && dyaw == 0.0f);
    assert(venide_input_consume_mouse_pitch(&dpitch) == 0 && dpitch == 0.0f);

    s_installed_filter(nullptr, &mev);
    assert(venide_input_consume_mouse_yaw(&dyaw) == 1);
    assert(std::fabs(dyaw - (-25.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);
    /* Consuming yaw leaves pitch untouched until pitch is consumed. */
    assert(venide_input_consume_mouse_pitch(&dpitch) == 1);
    assert(std::fabs(dpitch - (10.0f * venide_input_test::kBaseRadPerCount)) < 1e-6f);
    /* Second consume with no motion returns 0. */
    assert(venide_input_consume_mouse_yaw(&dyaw) == 0);
    assert(venide_input_consume_mouse_pitch(&dpitch) == 0);

    /* Stale gap (> 150 ms, e.g. returning from a menu) drops accumulated burst */
    venide_input_test::g_last_yaw_consume_ms.store(venide_input_test::now_ms() - 500);
    s_installed_filter(nullptr, &mev);
    assert(venide_input_consume_mouse_yaw(&dyaw) == 0 && dyaw == 0.0f);
    assert(venide_input_consume_mouse_pitch(&dpitch) == 1); /* pitch was still fresh */

    /* Optional keyboard camera keys still work on the right stick if bound */
    venide_input_test::g_cfg.binds[ACT_CAM_RIGHT] = kCodeL;
    venide_input_test::handle_key_event(kCodeL, true, false);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert(rd_word(ea, kOffAnalogRightX) == 255);
    assert(rd_word(ea, kOffAnalogRightY) == 128);
    venide_input_test::handle_key_event(kCodeL, false, false);
    venide_input_test::g_cfg.binds[ACT_CAM_RIGHT] = kCodeNone;

    /* Pressing Escape is SWALLOWED from SDL_PollEvent (returns 0 -> no quit!),
     * releases mouse capture, AND triggers START! */
    SDL_Event kev{};
    kev.type = SDL_KEYDOWN;
    kev.key.keysym.scancode = SDL_SCANCODE_ESCAPE;
    kev.key.keysym.sym = SDLK_ESCAPE;
    assert(s_installed_filter(nullptr, &kev) == 0);
    venide_input_frame_tick();
    assert(s_rel_mode == SDL_FALSE);
    assert(!venide_input_test::g_mouse_captured.load());
    assert(s_win_title == "Armored Core V");

    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert((rd_word(ea, kOffDigital1) & kPadStart) != 0);

    /* Non-Escape events (e.g. SDL_QUIT, F11) still pass through (return 1) */
    SDL_Event qev{};
    qev.type = SDL_QUIT;
    assert(s_installed_filter(nullptr, &qev) == 1);
    kev.key.keysym.scancode = SDL_SCANCODE_F11;
    kev.key.keysym.sym = SDLK_F11;
    assert(s_installed_filter(nullptr, &kev) == 1);

    /* WASD diagonal + physical gamepad merge:
     * - Physical gamepad Cross preserved alongside keyboard Square (R)
     * - Physical gamepad Left Stick overrides WASD when deflected */
    venide_input_test::clear_all_inputs();
    venide_input_test::handle_key_event(kCodeW, true, false);
    venide_input_test::handle_key_event(kCodeD, true, false);
    venide_input_test::handle_key_event(kCodeR, true, false);

    init_neutral_pad(ea, 24, 0, static_cast<uint16_t>(kPadCross >> 8), 128, 128);
    venide_input_merge_pad(ea, 24);
    assert((rd_word(ea, kOffDigital2) & (kPadCross >> 8)) != 0);
    assert((rd_word(ea, kOffDigital2) & (kPadSquare >> 8)) != 0);
    assert(rd_word(ea, kOffPressSquare) == 255);
    assert(rd_word(ea, kOffAnalogLeftX) > 210 && rd_word(ea, kOffAnalogLeftX) < 225);
    assert(rd_word(ea, kOffAnalogLeftY) > 30 && rd_word(ea, kOffAnalogLeftY) < 46);

    /* Physical stick deflected full left (10, 128) takes precedence over W+D */
    init_neutral_pad(ea, 8, 0, 0, 10, 128);
    venide_input_merge_pad(ea, 8);
    assert(rd_word(ea, kOffAnalogLeftX) == 10);
    assert(rd_word(ea, kOffAnalogLeftY) == 128);

    /* Unbound Return -> Cross, suppressed when LAlt is held (Alt+Enter) */
    venide_input_test::clear_all_inputs();
    venide_input_test::handle_key_event(kCodeReturn, true, false);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert((rd_word(ea, kOffDigital2) & (kPadCross >> 8)) != 0);

    venide_input_test::handle_key_event(kCodeLAlt, true, false);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert((rd_word(ea, kOffDigital2) & (kPadCross >> 8)) == 0);

    /* Wheel pulse triggers bound button */
    venide_input_test::g_cfg.binds[ACT_TRIANGLE] = kCodeWheelUp;
    venide_input_test::handle_mouse_wheel(1);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert((rd_word(ea, kOffDigital2) & (kPadTriangle >> 8)) != 0);

    /* Focus loss releases everything */
    venide_input_test::handle_focus_change(false);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert(rd_word(ea, kOffDigital1) == 0 && rd_word(ea, kOffDigital2) == 0);

    /* cellKb event queue flushed cleanly */
    s_kb_received.clear();
    venide_input_test::handle_key_event(kCodeA, true, false);
    venide_input_test::handle_key_event(kCodeA, false, false);
    venide_input_flush_kb();
    assert(s_kb_received.size() >= 2);
    assert(s_kb_received[s_kb_received.size() - 2] == std::make_pair(kCodeA, 1));
    assert(s_kb_received[s_kb_received.size() - 1] == std::make_pair(kCodeA, 0));
#endif
}

static void test_text_entry()
{
#if defined(VENIDE_INPUT_SDL2)
    const uint32_t ea = 0x2000;
    venide_input_test::clear_all_inputs();
    venide_input_test::g_window_focused.store(true);
    venide_input_attach_window("Armored Core V");

    auto type = [](const char* utf8) {
        SDL_Event ev{};
        ev.type = SDL_TEXTINPUT;
        std::snprintf(ev.text.text, sizeof(ev.text.text), "%s", utf8);
        s_installed_filter(nullptr, &ev);
    };
    auto tap = [](uint16_t code) {
        venide_input_test::handle_key_event(code, true, false);
        venide_input_test::handle_key_event(code, false, false);
    };

    /* Text events outside an entry are ignored */
    type("x");
    assert(venide_input_text_state() == VENIDE_TEXT_IDLE);

    const uint16_t prompt[] = { 'N', 'a', 'm', 'e', 0 };
    const uint16_t initial[] = { 'R', 'a', 0 };
    assert(venide_input_text_begin(prompt, initial, 5) == 1);
    venide_input_frame_tick();
    const std::vector<uint8_t> first = s_overlay;
    assert(std::count(first.begin(), first.end(), 255) > kOverlayW * kOverlayH); /* white text, not just alpha */
    assert(s_win_title == "Armored Core V");

    /* Typing edits the text, respects the limit, and never reaches pad or cellKb */
    s_kb_received.clear();
    type("v\xC3\xA9nX");          /* v, U+00E9, n, then X is over the limit of 5 */
    tap(kCodeBackspace);
    type("\xF0\x9F\x98\x80");     /* non-BMP is dropped */
    venide_input_test::handle_key_event(kCodeW, true, false);
    init_neutral_pad(ea, 8);
    venide_input_merge_pad(ea, 8);
    assert(rd_word(ea, kOffAnalogLeftY) == 128);
    venide_input_flush_kb();
    assert(s_kb_received.empty());
    venide_input_frame_tick();
    assert(!s_overlay.empty() && s_overlay != first);

    /* Enter confirms; the text comes back as UTF-16 and the overlay goes away */
    assert(venide_input_text_state() == VENIDE_TEXT_TYPING);
    tap(kCodeReturn);
    assert(venide_input_text_state() == VENIDE_TEXT_OK);
    uint16_t out[8] = {};
    assert(venide_input_text_end(out, 8) == 4);
    assert(out[0] == 'R' && out[1] == 'a' && out[2] == 'v' && out[3] == 0x00E9);
    assert(venide_input_text_state() == VENIDE_TEXT_IDLE);
    venide_input_frame_tick();
    assert(s_overlay.empty() && s_win_title == "Armored Core V");

    /* A line longer than the panel shrinks instead of running over the border */
    const std::vector<uint16_t> wide(64, 'W');
    std::vector<uint16_t> longest = wide;
    longest.push_back(0);
    assert(venide_input_text_begin(nullptr, longest.data(), 64) == 1);
    venide_input_frame_tick();
    for (int y = 3; y < kOverlayH - 3; ++y) assert(s_overlay[(y * kOverlayW + kOverlayPad / 2) * 4] == 16);
    assert(venide_input_text_end(nullptr, 0) == 0);

    /* Esc cancels and yields no text */
    assert(venide_input_text_begin(nullptr, initial, 5) == 1);
    tap(kCodeEscape);
    assert(venide_input_text_state() == VENIDE_TEXT_CANCELLED);
    assert(venide_input_text_end(out, 8) == 0);

    /* A title abort cancels too */
    assert(venide_input_text_begin(nullptr, nullptr, 5) == 1);
    venide_input_text_cancel();
    assert(venide_input_text_state() == VENIDE_TEXT_CANCELLED);
    assert(venide_input_text_end(out, 8) == 0);

    /* The pad can spell; the title sees none of its buttons until all are released */
    auto pad = [&](uint16_t btn) {
        init_neutral_pad(ea, 8, btn & 0xFF, btn >> 8);
        venide_input_merge_pad(ea, 8);
        return rd_word(ea, kOffDigital1) | rd_word(ea, kOffDigital2);
    };
    pad(0);
    assert(venide_input_text_begin(nullptr, nullptr, 5) == 1);
    assert(pad(kPadCross) == 0 && venide_input_text_state() == VENIDE_TEXT_TYPING); /* still held from the menu */
    for (uint16_t b : { kPadUp, kPadUp, kPadRight, kPadDown, kPadRight, kPadLeft }) { pad(0); assert(pad(b) == 0); }
    pad(0);
    assert(pad(kPadCross) == 0 && venide_input_text_state() == VENIDE_TEXT_OK);
    assert(venide_input_text_end(out, 8) == 2 && out[0] == 'B' && out[1] == '.');
    assert(pad(kPadCross) == 0);
    pad(0);
    assert(pad(kPadCross) != 0);
#endif
}

int main()
{
    test_config_and_key_names();
    test_native_mouse_camera_math();
    test_capture_escape_and_merge();
    test_text_entry();
    std::printf("test_venide_input: ALL PASSED\n");
    return 0;
}
