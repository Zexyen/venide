/*
 * Venide Mouse & Keyboard input subsystem (Armored Core V & Verdict Day).
 *
 * Architecture:
 *   - Runs in port/common/ without requiring upstream engine/cellPad.c edits.
 *   - On init, reads pc_settings.ini (VENIDE_SETTINGS_FILE or XDG/data dir)
 *     plus environment overrides, then sets PAD_NO_KEYBOARD=1 so ps3recomp's
 *     legacy hardcoded keyboard fallback stays disabled.
 *   - On Linux/SDL2, attaches an SDL_SetEventFilter on the window thread to
 *     capture keyboard, relative mouse motion, mouse buttons, mouse wheel, and
 *     focus events, while swallowing SDLK_ESCAPE so rsx_vulkan_backend does
 *     not hard-quit the game on Escape.
 *   - On Windows, subclasses the RSX window WndProc to register Raw Input for
 *     mouse deltas, manage ClipCursor/ShowCursor, and prevent VK_ESCAPE from
 *     destroying the window.
 *   - On macOS, polls Quartz CGEventSource* + CGGetLastMouseDelta while the
 *     application is active.
 *   - Merges KB+M input with physical gamepads in cellPadGetData(port 0) and
 *     forwards USB HID key events to cellKb_keyEvent() for cellKbRead().
 */
#include "venide_input.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <ApplicationServices/ApplicationServices.h>
#  include <objc/message.h>
#  include <objc/runtime.h>
#else
#  include <SDL2/SDL.h>
#  define VENIDE_INPUT_SDL2 1
#  if defined(PS3RECOMP_RSX_VULKAN)
#    include "rsx_vulkan_backend.h"
#    include "stb_truetype.h" /* implemented in the engine's cellFont.c */
#  endif
#endif

extern "C" {
extern uint8_t* vm_base;
void cellKb_keyEvent(uint32_t port, uint16_t keycode, int pressed);
}

namespace {

/* ---------------------------------------------------------------------------
 * Big-endian guest VM helpers (avoid pulling ppu_recomp.h into this unit)
 * -------------------------------------------------------------------------*/
static inline uint16_t guest_r16(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

static inline void guest_w16(uint32_t ea, uint16_t v)
{
    uint8_t* p = vm_base + ea;
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

/* ---------------------------------------------------------------------------
 * PS3 cellPad bitmasks & offsets (matching engine/libs/input/cellPad.h)
 * -------------------------------------------------------------------------*/
constexpr uint16_t kPadSelect   = 1u << 0;
constexpr uint16_t kPadL3       = 1u << 1;
constexpr uint16_t kPadR3       = 1u << 2;
constexpr uint16_t kPadStart    = 1u << 3;
constexpr uint16_t kPadUp       = 1u << 4;
constexpr uint16_t kPadRight    = 1u << 5;
constexpr uint16_t kPadDown     = 1u << 6;
constexpr uint16_t kPadLeft     = 1u << 7;
constexpr uint16_t kPadL2       = 1u << 8;
constexpr uint16_t kPadR2       = 1u << 9;
constexpr uint16_t kPadL1       = 1u << 10;
constexpr uint16_t kPadR1       = 1u << 11;
constexpr uint16_t kPadTriangle = 1u << 12;
constexpr uint16_t kPadCircle   = 1u << 13;
constexpr uint16_t kPadCross    = 1u << 14;
constexpr uint16_t kPadSquare   = 1u << 15;

constexpr uint32_t kOffDigital1      = 2;
constexpr uint32_t kOffDigital2      = 3;
constexpr uint32_t kOffAnalogRightX  = 4;
constexpr uint32_t kOffAnalogRightY  = 5;
constexpr uint32_t kOffAnalogLeftX   = 6;
constexpr uint32_t kOffAnalogLeftY   = 7;
constexpr uint32_t kOffPressRight    = 8;
constexpr uint32_t kOffPressLeft     = 9;
constexpr uint32_t kOffPressUp       = 10;
constexpr uint32_t kOffPressDown     = 11;
constexpr uint32_t kOffPressTriangle = 12;
constexpr uint32_t kOffPressCircle   = 13;
constexpr uint32_t kOffPressCross    = 14;
constexpr uint32_t kOffPressSquare   = 15;
constexpr uint32_t kOffPressL1       = 16;
constexpr uint32_t kOffPressR1       = 17;
constexpr uint32_t kOffPressL2       = 18;
constexpr uint32_t kOffPressR2       = 19;

/* ---------------------------------------------------------------------------
 * Unified host input codes:
 *   0x0000          = NONE (unbound)
 *   0x0004..0x00E7  = USB HID Usage Page 0x07 scancodes (matches SDL_Scancode)
 *   0x0101..0x0107  = Mouse buttons & scroll wheel pulses
 * -------------------------------------------------------------------------*/
constexpr uint16_t kCodeNone        = 0x0000;
constexpr uint16_t kCodeA           = 0x0004;
constexpr uint16_t kCodeB           = 0x0005;
constexpr uint16_t kCodeC           = 0x0006;
constexpr uint16_t kCodeD           = 0x0007;
constexpr uint16_t kCodeE           = 0x0008;
constexpr uint16_t kCodeF           = 0x0009;
constexpr uint16_t kCodeG           = 0x000A;
constexpr uint16_t kCodeH           = 0x000B;
constexpr uint16_t kCodeI           = 0x000C;
constexpr uint16_t kCodeJ           = 0x000D;
constexpr uint16_t kCodeK           = 0x000E;
constexpr uint16_t kCodeL           = 0x000F;
constexpr uint16_t kCodeM           = 0x0010;
constexpr uint16_t kCodeN           = 0x0011;
constexpr uint16_t kCodeO           = 0x0012;
constexpr uint16_t kCodeP           = 0x0013;
constexpr uint16_t kCodeQ           = 0x0014;
constexpr uint16_t kCodeR           = 0x0015;
constexpr uint16_t kCodeS           = 0x0016;
constexpr uint16_t kCodeT           = 0x0017;
constexpr uint16_t kCodeU           = 0x0018;
constexpr uint16_t kCodeV           = 0x0019;
constexpr uint16_t kCodeW           = 0x001A;
constexpr uint16_t kCodeX           = 0x001B;
constexpr uint16_t kCodeY           = 0x001C;
constexpr uint16_t kCodeZ           = 0x001D;
constexpr uint16_t kCode1           = 0x001E;
constexpr uint16_t kCode2           = 0x001F;
constexpr uint16_t kCode3           = 0x0020;
constexpr uint16_t kCode4           = 0x0021;
constexpr uint16_t kCode5           = 0x0022;
constexpr uint16_t kCode6           = 0x0023;
constexpr uint16_t kCode7           = 0x0024;
constexpr uint16_t kCode8           = 0x0025;
constexpr uint16_t kCode9           = 0x0026;
constexpr uint16_t kCode0           = 0x0027;
constexpr uint16_t kCodeReturn      = 0x0028;
constexpr uint16_t kCodeEscape      = 0x0029;
constexpr uint16_t kCodeBackspace   = 0x002A;
constexpr uint16_t kCodeTab         = 0x002B;
constexpr uint16_t kCodeSpace       = 0x002C;
constexpr uint16_t kCodeMinus       = 0x002D;
constexpr uint16_t kCodeEquals      = 0x002E;
constexpr uint16_t kCodeLBracket    = 0x002F;
constexpr uint16_t kCodeRBracket    = 0x0030;
constexpr uint16_t kCodeBackslash   = 0x0031;
constexpr uint16_t kCodeSemicolon   = 0x0033;
constexpr uint16_t kCodeApostrophe  = 0x0034;
constexpr uint16_t kCodeGrave       = 0x0035;
constexpr uint16_t kCodeComma       = 0x0036;
constexpr uint16_t kCodePeriod      = 0x0037;
constexpr uint16_t kCodeSlash       = 0x0038;
constexpr uint16_t kCodeCapsLock    = 0x0039;
constexpr uint16_t kCodeF1          = 0x003A;
constexpr uint16_t kCodeF2          = 0x003B;
constexpr uint16_t kCodeF3          = 0x003C;
constexpr uint16_t kCodeF4          = 0x003D;
constexpr uint16_t kCodeF5          = 0x003E;
constexpr uint16_t kCodeF6          = 0x003F;
constexpr uint16_t kCodeF7          = 0x0040;
constexpr uint16_t kCodeF8          = 0x0041;
constexpr uint16_t kCodeF9          = 0x0042;
constexpr uint16_t kCodeF10         = 0x0043;
constexpr uint16_t kCodeF11         = 0x0044;
constexpr uint16_t kCodeF12         = 0x0045;
constexpr uint16_t kCodeInsert      = 0x0049;
constexpr uint16_t kCodeHome        = 0x004A;
constexpr uint16_t kCodePageUp      = 0x004B;
constexpr uint16_t kCodeDelete      = 0x004C;
constexpr uint16_t kCodeEnd         = 0x004D;
constexpr uint16_t kCodePageDown    = 0x004E;
constexpr uint16_t kCodeRight       = 0x004F;
constexpr uint16_t kCodeLeft        = 0x0050;
constexpr uint16_t kCodeDown        = 0x0051;
constexpr uint16_t kCodeUp          = 0x0052;
constexpr uint16_t kCodeKpDivide    = 0x0054;
constexpr uint16_t kCodeKpMultiply  = 0x0055;
constexpr uint16_t kCodeKpMinus     = 0x0056;
constexpr uint16_t kCodeKpPlus      = 0x0057;
constexpr uint16_t kCodeKpEnter     = 0x0058;
constexpr uint16_t kCodeKp1         = 0x0059;
constexpr uint16_t kCodeKp2         = 0x005A;
constexpr uint16_t kCodeKp3         = 0x005B;
constexpr uint16_t kCodeKp4         = 0x005C;
constexpr uint16_t kCodeKp5         = 0x005D;
constexpr uint16_t kCodeKp6         = 0x005E;
constexpr uint16_t kCodeKp7         = 0x005F;
constexpr uint16_t kCodeKp8         = 0x0060;
constexpr uint16_t kCodeKp9         = 0x0061;
constexpr uint16_t kCodeKp0         = 0x0062;
constexpr uint16_t kCodeKpPeriod    = 0x0063;
constexpr uint16_t kCodeLCtrl       = 0x00E0;
constexpr uint16_t kCodeLShift      = 0x00E1;
constexpr uint16_t kCodeLAlt        = 0x00E2;
constexpr uint16_t kCodeRCtrl       = 0x00E4;
constexpr uint16_t kCodeRShift      = 0x00E5;
constexpr uint16_t kCodeRAlt        = 0x00E6;

constexpr uint16_t kCodeMouseLeft   = 0x0101;
constexpr uint16_t kCodeMouseRight  = 0x0102;
constexpr uint16_t kCodeMouseMiddle = 0x0103;
constexpr uint16_t kCodeMouseX1     = 0x0104;
constexpr uint16_t kCodeMouseX2     = 0x0105;
constexpr uint16_t kCodeWheelUp     = 0x0106;
constexpr uint16_t kCodeWheelDown   = 0x0107;
constexpr uint16_t kCodeMax         = 0x0110;

struct KeyNameEntry {
    const char* name;
    uint16_t    code;
};

constexpr KeyNameEntry kKeyTable[] = {
    { "NONE",         kCodeNone        },
    { "A",            kCodeA           }, { "B",            kCodeB           },
    { "C",            kCodeC           }, { "D",            kCodeD           },
    { "E",            kCodeE           }, { "F",            kCodeF           },
    { "G",            kCodeG           }, { "H",            kCodeH           },
    { "I",            kCodeI           }, { "J",            kCodeJ           },
    { "K",            kCodeK           }, { "L",            kCodeL           },
    { "M",            kCodeM           }, { "N",            kCodeN           },
    { "O",            kCodeO           }, { "P",            kCodeP           },
    { "Q",            kCodeQ           }, { "R",            kCodeR           },
    { "S",            kCodeS           }, { "T",            kCodeT           },
    { "U",            kCodeU           }, { "V",            kCodeV           },
    { "W",            kCodeW           }, { "X",            kCodeX           },
    { "Y",            kCodeY           }, { "Z",            kCodeZ           },
    { "1",            kCode1           }, { "2",            kCode2           },
    { "3",            kCode3           }, { "4",            kCode4           },
    { "5",            kCode5           }, { "6",            kCode6           },
    { "7",            kCode7           }, { "8",            kCode8           },
    { "9",            kCode9           }, { "0",            kCode0           },
    { "RETURN",       kCodeReturn      }, { "ENTER",        kCodeReturn      },
    { "ESCAPE",       kCodeEscape      }, { "ESC",          kCodeEscape      },
    { "BACKSPACE",    kCodeBackspace   }, { "TAB",          kCodeTab         },
    { "SPACE",        kCodeSpace       }, { "MINUS",        kCodeMinus       },
    { "EQUALS",       kCodeEquals      }, { "LBRACKET",     kCodeLBracket    },
    { "RBRACKET",     kCodeRBracket    }, { "BACKSLASH",    kCodeBackslash   },
    { "SEMICOLON",    kCodeSemicolon   }, { "APOSTROPHE",   kCodeApostrophe  },
    { "GRAVE",        kCodeGrave       }, { "COMMA",        kCodeComma       },
    { "PERIOD",       kCodePeriod      }, { "SLASH",        kCodeSlash       },
    { "CAPSLOCK",     kCodeCapsLock    },
    { "F1",           kCodeF1          }, { "F2",           kCodeF2          },
    { "F3",           kCodeF3          }, { "F4",           kCodeF4          },
    { "F5",           kCodeF5          }, { "F6",           kCodeF6          },
    { "F7",           kCodeF7          }, { "F8",           kCodeF8          },
    { "F9",           kCodeF9          }, { "F10",          kCodeF10         },
    { "F11",          kCodeF11         }, { "F12",          kCodeF12         },
    { "INSERT",       kCodeInsert      }, { "HOME",         kCodeHome        },
    { "PAGEUP",       kCodePageUp      }, { "DELETE",       kCodeDelete      },
    { "END",          kCodeEnd         }, { "PAGEDOWN",     kCodePageDown    },
    { "RIGHT",        kCodeRight       }, { "LEFT",         kCodeLeft        },
    { "DOWN",         kCodeDown        }, { "UP",           kCodeUp          },
    { "KP_DIVIDE",    kCodeKpDivide    }, { "KP_MULTIPLY",  kCodeKpMultiply  },
    { "KP_MINUS",     kCodeKpMinus     }, { "KP_PLUS",      kCodeKpPlus      },
    { "KP_ENTER",     kCodeKpEnter     },
    { "KP_1",         kCodeKp1         }, { "KP_2",         kCodeKp2         },
    { "KP_3",         kCodeKp3         }, { "KP_4",         kCodeKp4         },
    { "KP_5",         kCodeKp5         }, { "KP_6",         kCodeKp6         },
    { "KP_7",         kCodeKp7         }, { "KP_8",         kCodeKp8         },
    { "KP_9",         kCodeKp9         }, { "KP_0",         kCodeKp0         },
    { "KP_PERIOD",    kCodeKpPeriod    },
    { "LCTRL",        kCodeLCtrl       }, { "LSHIFT",       kCodeLShift      },
    { "LALT",         kCodeLAlt        }, { "RCTRL",        kCodeRCtrl       },
    { "RSHIFT",       kCodeRShift      }, { "RALT",         kCodeRAlt        },
    { "MOUSE_LEFT",   kCodeMouseLeft   }, { "LMB",          kCodeMouseLeft   },
    { "MOUSE_RIGHT",  kCodeMouseRight  }, { "RMB",          kCodeMouseRight  },
    { "MOUSE_MIDDLE", kCodeMouseMiddle }, { "MMB",          kCodeMouseMiddle },
    { "MOUSE_X1",     kCodeMouseX1     }, { "MOUSE_X2",     kCodeMouseX2     },
    { "WHEEL_UP",     kCodeWheelUp     }, { "WHEEL_DOWN",   kCodeWheelDown   },
};

enum ActionId {
    ACT_MOVE_UP = 0,
    ACT_MOVE_DOWN,
    ACT_MOVE_LEFT,
    ACT_MOVE_RIGHT,
    ACT_CAM_UP,
    ACT_CAM_DOWN,
    ACT_CAM_LEFT,
    ACT_CAM_RIGHT,
    ACT_DPAD_UP,
    ACT_DPAD_DOWN,
    ACT_DPAD_LEFT,
    ACT_DPAD_RIGHT,
    ACT_R2,
    ACT_L2,
    ACT_R1,
    ACT_L1,
    ACT_L3,
    ACT_R3,
    ACT_CROSS,
    ACT_CIRCLE,
    ACT_SQUARE,
    ACT_TRIANGLE,
    ACT_START,
    ACT_SELECT,
    ACT_MOUSE_CAPTURE,
    ACT_COUNT
};

struct ActionMeta {
    ActionId    id;
    const char* ini_key;
    const char* env_key;
    uint16_t    default_code;
};

constexpr ActionMeta kActions[ACT_COUNT] = {
    { ACT_MOVE_UP,       "bind_move_up",       "VENIDE_BIND_MOVE_UP",       kCodeW           },
    { ACT_MOVE_DOWN,     "bind_move_down",     "VENIDE_BIND_MOVE_DOWN",     kCodeS           },
    { ACT_MOVE_LEFT,     "bind_move_left",     "VENIDE_BIND_MOVE_LEFT",     kCodeA           },
    { ACT_MOVE_RIGHT,    "bind_move_right",    "VENIDE_BIND_MOVE_RIGHT",    kCodeD           },
    { ACT_CAM_UP,        "bind_cam_up",        "VENIDE_BIND_CAM_UP",        kCodeNone        },
    { ACT_CAM_DOWN,      "bind_cam_down",      "VENIDE_BIND_CAM_DOWN",      kCodeNone        },
    { ACT_CAM_LEFT,      "bind_cam_left",      "VENIDE_BIND_CAM_LEFT",      kCodeNone        },
    { ACT_CAM_RIGHT,     "bind_cam_right",     "VENIDE_BIND_CAM_RIGHT",     kCodeNone        },
    { ACT_DPAD_UP,       "bind_dpad_up",       "VENIDE_BIND_DPAD_UP",       kCodeUp          },
    { ACT_DPAD_DOWN,     "bind_dpad_down",     "VENIDE_BIND_DPAD_DOWN",     kCodeDown        },
    { ACT_DPAD_LEFT,     "bind_dpad_left",     "VENIDE_BIND_DPAD_LEFT",     kCodeLeft        },
    { ACT_DPAD_RIGHT,    "bind_dpad_right",    "VENIDE_BIND_DPAD_RIGHT",    kCodeRight       },
    { ACT_R2,            "bind_r2",            "VENIDE_BIND_R2",            kCodeMouseLeft   },
    { ACT_L2,            "bind_l2",            "VENIDE_BIND_L2",            kCodeMouseRight  },
    { ACT_R1,            "bind_r1",            "VENIDE_BIND_R1",            kCodeLShift      },
    { ACT_L1,            "bind_l1",            "VENIDE_BIND_L1",            kCodeSpace       },
    { ACT_L3,            "bind_l3",            "VENIDE_BIND_L3",            kCodeLCtrl       },
    { ACT_R3,            "bind_r3",            "VENIDE_BIND_R3",            kCodeMouseMiddle },
    { ACT_CROSS,         "bind_cross",         "VENIDE_BIND_CROSS",         kCodeE           },
    { ACT_CIRCLE,        "bind_circle",        "VENIDE_BIND_CIRCLE",        kCodeQ           },
    { ACT_SQUARE,        "bind_square",        "VENIDE_BIND_SQUARE",        kCodeR           },
    { ACT_TRIANGLE,      "bind_triangle",      "VENIDE_BIND_TRIANGLE",      kCodeF           },
    { ACT_START,         "bind_start",         "VENIDE_BIND_START",         kCodeEscape      },
    { ACT_SELECT,        "bind_select",        "VENIDE_BIND_SELECT",        kCodeTab         },
    { ACT_MOUSE_CAPTURE, "bind_mouse_capture", "VENIDE_BIND_MOUSE_CAPTURE", kCodeF8          },
};

enum class CaptureMode {
    Click = 0,
    Always = 1,
    Off = 2,
};

struct InputConfig {
    bool        enabled         = true;
    bool        mouse_look      = true;
    CaptureMode capture_mode    = CaptureMode::Click;
    int         sensitivity_pct = 100;   /* 10..200 */
    bool        invert_x        = false;
    bool        invert_y        = false;
    uint16_t    binds[ACT_COUNT] = {};
};

struct KbEvent {
    uint16_t code;
    int      pressed;
};

/* ---------------------------------------------------------------------------
 * Global state
 * -------------------------------------------------------------------------*/
static InputConfig        g_cfg;
static std::atomic<bool>  g_inited{false};
static std::atomic<bool>  g_window_focused{true};
static std::atomic<bool>  g_mouse_captured{false};
static std::atomic<bool>  g_want_capture{false};
static std::atomic<bool>  g_capture_dirty{false};
static std::atomic<bool>  g_swallow_lmb_until_up{false};
static std::atomic<int>   g_mouse_dx{0};
static std::atomic<int>   g_mouse_dy{0};

/* Per-code state (written on window thread, read on guest PPU thread). */
static std::atomic<uint8_t>  g_down[kCodeMax];
/* Wheel pulses stay active until monotonic timestamp (ms) so 30 Hz guest
 * polling never misses a quick scroll notch. */
static std::atomic<uint64_t> g_wheel_up_until_ms{0};
static std::atomic<uint64_t> g_wheel_down_until_ms{0};

/* Last time each native camera axis was polled by an active game camera hook.
 * If > kCameraStaleMs elapses (menus, briefings, loading screens), the next
 * poll discards accumulated mouse counts so entering gameplay never snaps. */
constexpr uint64_t kCameraStaleMs = 150;
static std::atomic<uint64_t> g_last_yaw_consume_ms{0};
static std::atomic<uint64_t> g_last_pitch_consume_ms{0};

/* Thread-safe cellKb event queue (window thread -> guest PPU thread). */
static std::mutex           g_kb_mu;
static std::vector<KbEvent> g_kb_queue;

static std::string g_base_title = "Venide";

/* Native text entry (stands in for the PS3 on-screen keyboard). The window
 * thread types into g_text, the guest thread starts and collects it. */
static std::mutex        g_text_mu;
static std::u16string    g_text, g_text_prompt;
static uint32_t          g_text_limit = 0;
static std::atomic<int>  g_text_state{VENIDE_TEXT_IDLE};
static std::atomic<bool> g_text_dirty{false};   /* the overlay needs a redraw */
static std::atomic<uint16_t> g_text_pad{0};     /* pad buttons the entry has already acted on */
static std::atomic<bool> g_title_dirty{false};
static std::atomic<bool> g_window_attached{false};

#if defined(VENIDE_INPUT_SDL2)
static SDL_Window* g_sdl_window = nullptr;
#elif defined(_WIN32)
static HWND    g_win_hwnd      = nullptr;
static WNDPROC g_win_prev_proc = nullptr;
#endif

static uint64_t now_us()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

static uint64_t now_ms()
{
    return now_us() / 1000ull;
}

static std::string trim_str(const std::string& s)
{
    const char* ws = " \t\r\n";
    auto a = s.find_first_not_of(ws);
    if (a == std::string::npos) return {};
    auto b = s.find_last_not_of(ws);
    return s.substr(a, b - a + 1);
}

static std::string upper_str(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

static bool parse_bool_str(const std::string& v, bool fallback)
{
    std::string low;
    low.reserve(v.size());
    for (char c : v) low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (low == "1" || low == "on" || low == "true" || low == "yes") return true;
    if (low == "0" || low == "off" || low == "false" || low == "no") return false;
    return fallback;
}

static uint16_t parse_key_name(const std::string& raw, uint16_t fallback)
{
    std::string u = upper_str(trim_str(raw));
    if (u.empty()) return fallback;
    for (const auto& entry : kKeyTable) {
        if (u == entry.name) return entry.code;
    }
    return fallback;
}

static const char* key_name_of(uint16_t code)
{
    for (const auto& entry : kKeyTable) {
        if (entry.code == code) return entry.name;
    }
    return "NONE";
}

static std::map<std::string, std::string> load_settings_ini()
{
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    if (const char* f = std::getenv("VENIDE_SETTINGS_FILE"); f && *f) {
        candidates.emplace_back(f);
    }
    if (const char* rl = std::getenv("RECOMPLAUNCHER_DATA"); rl && *rl) {
        candidates.emplace_back(fs::path(rl) / "pc_settings.ini");
    }
#if !defined(_WIN32)
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        candidates.emplace_back(fs::path(xdg) / "venide" / "pc_settings.ini");
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        candidates.emplace_back(fs::path(home) / ".local" / "share" / "venide" / "pc_settings.ini");
    }
#endif
    candidates.emplace_back(fs::path("pc_settings.ini"));

    std::map<std::string, std::string> out;
    for (const auto& path : candidates) {
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        std::string line;
        bool first = true;
        while (std::getline(in, line)) {
            if (first && line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
            first = false;
            if (line.empty() || line[0] == '#') continue;
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim_str(line.substr(0, eq));
            if (!k.empty()) out[k] = trim_str(line.substr(eq + 1));
        }
        break;
    }
    return out;
}

static void apply_config_map(InputConfig& cfg, const std::map<std::string, std::string>& ini)
{
    cfg = InputConfig{};
    for (int i = 0; i < ACT_COUNT; ++i) {
        cfg.binds[i] = kActions[i].default_code;
    }

    auto get_ini = [&](const char* k) -> const std::string* {
        auto it = ini.find(k);
        return it == ini.end() ? nullptr : &it->second;
    };

    if (auto* v = get_ini("keyboard_pad")) cfg.enabled = parse_bool_str(*v, true);
    if (auto* v = get_ini("mouse_look")) cfg.mouse_look = parse_bool_str(*v, true);
    if (auto* v = get_ini("mouse_capture")) {
        std::string m = upper_str(*v);
        if (m == "ALWAYS") cfg.capture_mode = CaptureMode::Always;
        else if (m == "OFF") cfg.capture_mode = CaptureMode::Off;
        else cfg.capture_mode = CaptureMode::Click;
    }
    if (auto* v = get_ini("mouse_sensitivity")) {
        int n = std::atoi(v->c_str());
        if (n >= 10 && n <= 200) cfg.sensitivity_pct = n;
    }
    if (auto* v = get_ini("mouse_invert_x")) cfg.invert_x = parse_bool_str(*v, false);
    if (auto* v = get_ini("mouse_invert_y")) cfg.invert_y = parse_bool_str(*v, false);

    for (int i = 0; i < ACT_COUNT; ++i) {
        if (auto* v = get_ini(kActions[i].ini_key)) {
            cfg.binds[i] = parse_key_name(*v, cfg.binds[i]);
        }
    }

    /* Environment overrides take precedence over pc_settings.ini. */
    if (const char* e = std::getenv("PAD_NO_KEYBOARD"); e && *e && std::strcmp(e, "0") != 0) {
        cfg.enabled = false;
    }
    if (const char* e = std::getenv("VENIDE_MOUSE_LOOK"); e && *e) {
        cfg.mouse_look = parse_bool_str(e, cfg.mouse_look);
    }
    if (const char* e = std::getenv("VENIDE_MOUSE_CAPTURE"); e && *e) {
        std::string m = upper_str(e);
        if (m == "ALWAYS") cfg.capture_mode = CaptureMode::Always;
        else if (m == "OFF") cfg.capture_mode = CaptureMode::Off;
        else if (m == "CLICK") cfg.capture_mode = CaptureMode::Click;
    }
    if (const char* e = std::getenv("VENIDE_MOUSE_SENS"); e && *e) {
        int n = std::atoi(e);
        if (n >= 10 && n <= 200) cfg.sensitivity_pct = n;
    }
    if (const char* e = std::getenv("VENIDE_MOUSE_INVERT_X"); e && *e) {
        cfg.invert_x = parse_bool_str(e, cfg.invert_x);
    }
    if (const char* e = std::getenv("VENIDE_MOUSE_INVERT_Y"); e && *e) {
        cfg.invert_y = parse_bool_str(e, cfg.invert_y);
    }
    for (int i = 0; i < ACT_COUNT; ++i) {
        if (const char* e = std::getenv(kActions[i].env_key); e && *e) {
            cfg.binds[i] = parse_key_name(e, cfg.binds[i]);
        }
    }
}

static void clear_all_inputs()
{
    for (uint16_t c = 0; c < kCodeMax; ++c) {
        g_down[c].store(0, std::memory_order_relaxed);
    }
    g_mouse_dx.store(0, std::memory_order_relaxed);
    g_mouse_dy.store(0, std::memory_order_relaxed);
    g_wheel_up_until_ms.store(0, std::memory_order_relaxed);
    g_wheel_down_until_ms.store(0, std::memory_order_relaxed);
    g_swallow_lmb_until_up.store(false, std::memory_order_relaxed);
    g_last_yaw_consume_ms.store(0, std::memory_order_relaxed);
    g_last_pitch_consume_ms.store(0, std::memory_order_relaxed);
}

static void request_capture(bool want)
{
    if (!g_cfg.enabled || !g_cfg.mouse_look || g_cfg.capture_mode == CaptureMode::Off) {
        want = false;
    }
    g_want_capture.store(want, std::memory_order_release);
    g_capture_dirty.store(true, std::memory_order_release);
}

static void queue_kb_event(uint16_t hid_code, int pressed)
{
    if (hid_code == 0 || hid_code > 0xFFu) return;
    std::lock_guard<std::mutex> lk(g_kb_mu);
    if (g_kb_queue.size() < 256) {
        g_kb_queue.push_back({ hid_code, pressed ? 1 : 0 });
    }
}

/* One typed UTF-16 unit from the host's text events. */
static void text_put(char16_t ch)
{
    /* shortcut: BMP only, so emoji and other surrogate pairs are dropped; store pairs if a title needs them. */
    if (ch < 0x20 || ch == 0x7F || (ch >= 0xD800 && ch <= 0xDFFF)) return;
    std::lock_guard<std::mutex> lk(g_text_mu);
    if (g_text_state.load() != VENIDE_TEXT_TYPING || g_text.size() >= g_text_limit) return;
    g_text.push_back(ch);
    g_text_dirty.store(true);
}

static void text_put_utf8(const char* s)
{
    for (auto* p = reinterpret_cast<const unsigned char*>(s); *p; ) {
        uint32_t cp = *p++;
        int n = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
        cp &= n ? (0x3Fu >> n) : 0x7Fu;
        while (n-- > 0 && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 0x3Fu);
        if (cp <= 0xFFFF) text_put(static_cast<char16_t>(cp));
    }
}

/* True while a text entry is up: the key edits the text and must not reach
 * cellKb or the mouse-capture hotkeys. */
static bool text_key(uint16_t code, bool pressed)
{
    std::lock_guard<std::mutex> lk(g_text_mu);
    const int st = g_text_state.load();
    if (st == VENIDE_TEXT_IDLE) return false;
    if (st != VENIDE_TEXT_TYPING || !pressed) return true;
    if (code == kCodeBackspace) {
        if (!g_text.empty()) g_text.pop_back();
    } else if (code == kCodeReturn || code == kCodeKpEnter) {
        g_text_state.store(VENIDE_TEXT_OK);
    } else if (code == kCodeEscape) {
        g_text_state.store(VENIDE_TEXT_CANCELLED);
    }
#if defined(__APPLE__)
    /* shortcut: macOS polls key state and gets no text events, so only US-layout
     * letters, digits and space can be typed; add an NSEvent monitor for more. */
    else if (!g_down[kCodeLCtrl].load() && g_text.size() < g_text_limit) {
        const bool shift = g_down[kCodeLShift].load() || g_down[kCodeRShift].load();
        char16_t c = 0;
        if (code >= kCodeA && code <= kCodeZ)      c = static_cast<char16_t>((shift ? u'A' : u'a') + (code - kCodeA));
        else if (code >= kCode1 && code <= kCode9) c = static_cast<char16_t>(u'1' + (code - kCode1));
        else if (code == kCode0)                   c = u'0';
        else if (code == kCodeSpace)               c = u' ';
        if (c) g_text.push_back(c);
    }
#endif
    g_text_dirty.store(true);
    return true;
}

/* Pad side of a text entry, so a name can be set without a keyboard: up/down
 * changes the last letter, right adds one, left deletes, Cross or START
 * confirms, Circle cancels. Returns true while the title must not see the
 * buttons, which lasts until the one that closed the entry is released. */
static bool text_pad(uint16_t btn, uint64_t t_ms)
{
    static constexpr std::u16string_view kLetters =
        u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_.";
    static uint64_t repeat_ms = 0;
    std::lock_guard<std::mutex> lk(g_text_mu);
    const uint16_t prev = g_text_pad.exchange(btn);
    const int st = g_text_state.load();
    if (st == VENIDE_TEXT_IDLE) {
        g_text_pad.store(prev ? btn : 0);
        return prev && btn;
    }
    uint16_t hit = btn & ~prev;
    if (hit) repeat_ms = t_ms + 400;
    else if (t_ms >= repeat_ms) { hit = btn & (kPadUp | kPadDown); repeat_ms = t_ms + 80; }
    if (st != VENIDE_TEXT_TYPING || !hit) return true;

    if (hit & (kPadCross | kPadStart)) g_text_state.store(VENIDE_TEXT_OK);
    else if (hit & kPadCircle)         g_text_state.store(VENIDE_TEXT_CANCELLED);
    else if (hit & kPadLeft) { if (!g_text.empty()) g_text.pop_back(); }
    else if (hit & (kPadUp | kPadDown | kPadRight)) {
        if (g_text.empty() || (hit & kPadRight)) {
            if (g_text.size() < g_text_limit) g_text.push_back(kLetters[0]);
        } else {
            const size_t n = kLetters.size(), at = kLetters.find(g_text.back());
            g_text.back() = at == kLetters.npos ? kLetters[0]
                                                : kLetters[(at + ((hit & kPadUp) ? 1 : n - 1)) % n];
        }
    }
    g_text_dirty.store(true);
    return true;
}

static std::string current_title()
{
    std::string t = g_base_title;
    if (g_mouse_captured.load(std::memory_order_acquire)) {
        t += "  [Mouse Locked — ";
        t += key_name_of(g_cfg.binds[ACT_MOUSE_CAPTURE]);
        t += " / Esc to release]";
    }
    return t;
}

static void handle_key_event(uint16_t code, bool pressed, bool repeat)
{
    if (code == kCodeNone || code >= kCodeMax) return;
    g_down[code].store(pressed ? 1 : 0, std::memory_order_relaxed);
    if (text_key(code, pressed)) return;

    if (code <= 0xFFu && !repeat) {
        queue_kb_event(code, pressed ? 1 : 0);
    }

    if (pressed && !repeat) {
        if (code == g_cfg.binds[ACT_MOUSE_CAPTURE] && code != kCodeNone) {
            bool cur = g_want_capture.load(std::memory_order_acquire);
            request_capture(!cur);
        } else if (code == kCodeEscape && g_mouse_captured.load(std::memory_order_acquire)) {
            /* Release mouse capture on Escape while still letting Escape
             * trigger START (Pause) if bound to it. */
            request_capture(false);
        }
    }
}

static void handle_mouse_button(uint16_t code, bool pressed)
{
    if (code == kCodeNone || code >= kCodeMax) return;

    if (code == kCodeMouseLeft && pressed &&
        g_cfg.enabled && g_cfg.mouse_look &&
        g_cfg.capture_mode != CaptureMode::Off &&
        !g_mouse_captured.load(std::memory_order_acquire)) {
        /* First left-click inside the window locks the mouse without firing. */
        g_swallow_lmb_until_up.store(true, std::memory_order_release);
        request_capture(true);
        return;
    }

    if (code == kCodeMouseLeft && !pressed &&
        g_swallow_lmb_until_up.exchange(false, std::memory_order_acq_rel)) {
        g_down[code].store(0, std::memory_order_relaxed);
        return;
    }

    if (code == kCodeMouseLeft && g_swallow_lmb_until_up.load(std::memory_order_acquire)) {
        return;
    }

    g_down[code].store(pressed ? 1 : 0, std::memory_order_relaxed);
}

static void handle_mouse_motion(int dx, int dy)
{
    if (!g_cfg.enabled || !g_cfg.mouse_look) return;
    if (!g_window_focused.load(std::memory_order_acquire)) return;
    if (g_cfg.capture_mode != CaptureMode::Off &&
        !g_mouse_captured.load(std::memory_order_acquire)) {
        return;
    }
    if (dx != 0) g_mouse_dx.fetch_add(dx, std::memory_order_relaxed);
    if (dy != 0) g_mouse_dy.fetch_add(dy, std::memory_order_relaxed);
}

static void handle_mouse_wheel(int wy)
{
    if (wy == 0) return;
    constexpr uint64_t kWheelPulseMs = 80;
    uint64_t until = now_ms() + kWheelPulseMs;
    if (wy > 0) g_wheel_up_until_ms.store(until, std::memory_order_release);
    else        g_wheel_down_until_ms.store(until, std::memory_order_release);
}

static void handle_focus_change(bool focused)
{
    g_window_focused.store(focused, std::memory_order_release);
    if (!focused) {
        clear_all_inputs();
        request_capture(false);
    } else if (g_cfg.enabled && g_cfg.mouse_look && g_cfg.capture_mode == CaptureMode::Always) {
        request_capture(true);
    }
}

static bool is_code_active(uint16_t code, uint64_t t_ms)
{
    if (code == kCodeNone || code >= kCodeMax) return false;
    if (code == kCodeWheelUp)   return t_ms < g_wheel_up_until_ms.load(std::memory_order_acquire);
    if (code == kCodeWheelDown) return t_ms < g_wheel_down_until_ms.load(std::memory_order_acquire);
    return g_down[code].load(std::memory_order_relaxed) != 0;
}

static bool is_code_bound_anywhere(uint16_t code)
{
    if (code == kCodeNone) return false;
    for (int i = 0; i < ACT_COUNT; ++i) {
        if (g_cfg.binds[i] == code) return true;
    }
    return false;
}

/* ---------------------------------------------------------------------------
 * Raw mouse counts -> direct camera rotation deltas (radians)
 *
 * Linear 1:1 raw mouse translation with zero stick deadzone, zero velocity
 * smoothing, and zero turn-rate ceiling. Consumed directly by per-game native
 * camera/turn hooks rather than emulating the DualShock 3 right stick.
 *
 * Right-handed +Y-up, -Z-forward convention (Dantelion2 / PS3 vectormath):
 *   - Moving mouse RIGHT (dx > 0) turns clockwise around +Y (negative yaw)
 *   - Moving mouse UP    (dy < 0) pitches upward around +X (positive pitch)
 * -------------------------------------------------------------------------*/
constexpr float kBaseRadPerCount = 0.0022f; /* ~0.126 deg/count at 100% sens */

static void compute_mouse_camera_rad(int dx, int dy, const InputConfig& cfg,
                                     float& out_dyaw_rad, float& out_dpitch_rad)
{
    out_dyaw_rad = 0.0f;
    out_dpitch_rad = 0.0f;
    if (!cfg.enabled || !cfg.mouse_look) return;

    const float sens = std::clamp(cfg.sensitivity_pct, 10, 200) / 100.0f;
    const float rad_per_count = kBaseRadPerCount * sens;

    float dyaw = -static_cast<float>(dx) * rad_per_count;
    float dpitch = -static_cast<float>(dy) * rad_per_count;
    if (cfg.invert_x) dyaw = -dyaw;
    if (cfg.invert_y) dpitch = -dpitch;

    out_dyaw_rad = dyaw;
    out_dpitch_rad = dpitch;
}

/* ---------------------------------------------------------------------------
 * Text entry overlay: a panel over the game picture with three centred lines.
 * platform_show_overlay() runs on the window thread; NULL hides the panel.
 * -------------------------------------------------------------------------*/
constexpr int kOverlayW = 1200, kOverlayH = 300, kOverlayPad = 40;
constexpr int kOverlayLines = 1440;  /* window height the sizes are for; scales with the window */

struct OverlayLine {
    std::u16string text;
    int            size, middle;     /* font height and the line's centre, in panel pixels */
    uint8_t        r, g, b;
};
using Overlay = std::array<OverlayLine, 3>;

static Overlay make_overlay_locked() /* g_text_mu held */
{
    Overlay o{{
        { g_text_prompt, 46, 60, 170, 180, 190 },
        { g_text + u'_', 80, 150, 255, 255, 255 },
        { u"Enter / Cross = OK     Esc / Circle = Cancel     D-pad = Letters", 34, 246, 170, 180, 190 },
    }};
    for (char16_t& c : o[0].text) if (c < 0x20) c = u' '; /* prompts carry line breaks */
    return o;
}

/* ---------------------------------------------------------------------------
 * Platform window/event hooks
 * -------------------------------------------------------------------------*/
#if defined(VENIDE_INPUT_SDL2)

static uint16_t sdl_button_to_code(uint8_t btn)
{
    switch (btn) {
        case SDL_BUTTON_LEFT:   return kCodeMouseLeft;
        case SDL_BUTTON_RIGHT:  return kCodeMouseRight;
        case SDL_BUTTON_MIDDLE: return kCodeMouseMiddle;
        case SDL_BUTTON_X1:     return kCodeMouseX1;
        case SDL_BUTTON_X2:     return kCodeMouseX2;
        default:                return kCodeNone;
    }
}

static int SDLCALL venide_sdl_event_filter(void* /*userdata*/, SDL_Event* e)
{
    if (!e) return 1;

    switch (e->type) {
        case SDL_KEYDOWN: {
            const uint16_t sc = static_cast<uint16_t>(e->key.keysym.scancode);
            if (!g_sdl_window && e->key.windowID) {
                g_sdl_window = SDL_GetWindowFromID(e->key.windowID);
            }
            handle_key_event(sc, true, e->key.repeat != 0);
            /* Swallow Escape so rsx_vulkan_backend_pump_messages() does NOT
             * kill the game process when the user presses Escape. */
            if (e->key.keysym.sym == SDLK_ESCAPE) {
                return 0;
            }
            return 1;
        }
        case SDL_KEYUP: {
            const uint16_t sc = static_cast<uint16_t>(e->key.keysym.scancode);
            handle_key_event(sc, false, false);
            return 1;
        }
        case SDL_TEXTINPUT:
            text_put_utf8(e->text.text);
            return 1;
        case SDL_MOUSEMOTION: {
            if (!g_sdl_window && e->motion.windowID) {
                g_sdl_window = SDL_GetWindowFromID(e->motion.windowID);
            }
            handle_mouse_motion(e->motion.xrel, e->motion.yrel);
            return 1;
        }
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            if (!g_sdl_window && e->button.windowID) {
                g_sdl_window = SDL_GetWindowFromID(e->button.windowID);
            }
            handle_mouse_button(sdl_button_to_code(e->button.button),
                                e->type == SDL_MOUSEBUTTONDOWN);
            return 1;
        }
        case SDL_MOUSEWHEEL: {
            int wy = e->wheel.y;
            if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) wy = -wy;
            handle_mouse_wheel(wy);
            return 1;
        }
        case SDL_WINDOWEVENT: {
            if (!g_sdl_window && e->window.windowID) {
                g_sdl_window = SDL_GetWindowFromID(e->window.windowID);
            }
            if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                e->window.event == SDL_WINDOWEVENT_MINIMIZED) {
                handle_focus_change(false);
            } else if (e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                handle_focus_change(true);
            }
            return 1;
        }
        default:
            return 1;
    }
}

static void platform_apply_capture_on_window_thread(bool want)
{
    if (!g_sdl_window) {
        g_sdl_window = SDL_GetKeyboardFocus();
        if (!g_sdl_window) g_sdl_window = SDL_GetMouseFocus();
    }
    if (SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE) == 0) {
        g_mouse_captured.store(want, std::memory_order_release);
        g_title_dirty.store(true);
    }
}

static void platform_set_title(const std::string& utf8)
{
    if (g_sdl_window) SDL_SetWindowTitle(g_sdl_window, utf8.c_str());
}

#if defined(PS3RECOMP_RSX_VULKAN)
static_assert(kOverlayW == RSX_VK_OVERLAY_W && kOverlayH == RSX_VK_OVERLAY_H &&
              kOverlayLines == RSX_VK_OVERLAY_LINES);

/* shortcut: one system font, so characters it lacks (often CJK) draw as boxes; pick a font per character if a title needs them. */
static const stbtt_fontinfo* overlay_font()
{
    static std::vector<char> data;
    static stbtt_fontinfo    font;
    static const bool ok = [] {
        char path[1024] = {};
        if (FILE* p = popen("fc-match -f '%{file}' sans", "r")) {
            if (!std::fgets(path, sizeof(path), p)) path[0] = 0;
            pclose(p);
        }
        std::ifstream f(path, std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(f), {});
        const auto* d = reinterpret_cast<const unsigned char*>(data.data());
        const int off = data.empty() ? -1 : stbtt_GetFontOffsetForIndex(d, 0);
        if (off >= 0 && stbtt_InitFont(&font, d, off)) return true;
        std::fprintf(stderr, "[venide/osk] no usable system font (fc-match gave '%s'): the text box cannot be drawn\n", path);
        return false;
    }();
    return ok ? &font : nullptr;
}

static void overlay_draw_line(std::vector<uint8_t>& px, const stbtt_fontinfo* font, const OverlayLine& l)
{
    int units = 0, ascent = 0, descent = 0;
    for (char16_t c : l.text) {
        int adv = 0;
        stbtt_GetCodepointHMetrics(font, c, &adv, nullptr);
        units += adv;
    }
    if (!units) return;
    stbtt_GetFontVMetrics(font, &ascent, &descent, nullptr);
    /* A line too long for the panel shrinks to fit. */
    const float scale = std::min(stbtt_ScaleForPixelHeight(font, static_cast<float>(l.size)),
                                 static_cast<float>(kOverlayW - 2 * kOverlayPad) / units);
    const int baseline = l.middle + static_cast<int>(std::lround((ascent + descent) * scale / 2));
    float x = (kOverlayW - units * scale) / 2;
    for (char16_t c : l.text) {
        int w = 0, h = 0, ox = 0, oy = 0, adv = 0;
        if (unsigned char* bmp = stbtt_GetCodepointBitmap(font, scale, scale, c, &w, &h, &ox, &oy)) {
            for (int i = 0; i < w * h; ++i) {
                const int dx = static_cast<int>(x) + ox + i % w, dy = baseline + oy + i / w;
                if (dx < 0 || dx >= kOverlayW || dy < 0 || dy >= kOverlayH) continue;
                uint8_t* p = &px[(static_cast<size_t>(dy) * kOverlayW + dx) * 4];
                const uint8_t rgb[3] = { l.r, l.g, l.b };
                for (int k = 0; k < 3; ++k) p[k] = static_cast<uint8_t>(p[k] + (rgb[k] - p[k]) * bmp[i] / 255);
            }
            stbtt_FreeBitmap(bmp, nullptr);
        }
        stbtt_GetCodepointHMetrics(font, c, &adv, nullptr);
        x += adv * scale;
    }
}

static void platform_show_overlay(const Overlay* o)
{
    const stbtt_fontinfo* font = o ? overlay_font() : nullptr;
    if (!font) { rsx_vulkan_backend_set_overlay(nullptr); return; }
    std::vector<uint8_t> px(static_cast<size_t>(kOverlayW) * kOverlayH * 4);
    for (int i = 0; i < kOverlayW * kOverlayH; ++i) {
        const int x = i % kOverlayW, y = i / kOverlayW;
        const bool edge = x < 3 || y < 3 || x >= kOverlayW - 3 || y >= kOverlayH - 3;
        const uint8_t c[4] = { uint8_t(edge ? 120 : 16), uint8_t(edge ? 130 : 20), uint8_t(edge ? 140 : 26), 255 };
        std::copy(c, c + 4, &px[static_cast<size_t>(i) * 4]);
    }
    for (const OverlayLine& l : *o) overlay_draw_line(px, font, l);
    rsx_vulkan_backend_set_overlay(px.data());
}
#else
static void platform_show_overlay(const Overlay*) {} /* the null backend shows no picture to draw over */
#endif

#elif defined(_WIN32)

static uint16_t win_vk_to_code(WPARAM wp, LPARAM lp)
{
    const bool ext = (lp & (1 << 24)) != 0;
    const UINT scan = (static_cast<UINT>(lp) >> 16) & 0xFFu;
    switch (wp) {
        case VK_RETURN:   return ext ? kCodeKpEnter : kCodeReturn;
        case VK_ESCAPE:   return kCodeEscape;
        case VK_BACK:     return kCodeBackspace;
        case VK_TAB:      return kCodeTab;
        case VK_SPACE:    return kCodeSpace;
        case VK_SHIFT:    return (MapVirtualKeyA(scan, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT) ? kCodeRShift : kCodeLShift;
        case VK_CONTROL:  return ext ? kCodeRCtrl : kCodeLCtrl;
        case VK_MENU:     return ext ? kCodeRAlt : kCodeLAlt;
        case VK_UP:       return kCodeUp;
        case VK_DOWN:     return kCodeDown;
        case VK_LEFT:     return kCodeLeft;
        case VK_RIGHT:    return kCodeRight;
        case VK_INSERT:   return kCodeInsert;
        case VK_DELETE:   return kCodeDelete;
        case VK_HOME:     return kCodeHome;
        case VK_END:      return kCodeEnd;
        case VK_PRIOR:    return kCodePageUp;
        case VK_NEXT:     return kCodePageDown;
        case VK_CAPITAL:  return kCodeCapsLock;
        case VK_OEM_MINUS:  return kCodeMinus;
        case VK_OEM_PLUS:   return kCodeEquals;
        case VK_OEM_4:      return kCodeLBracket;
        case VK_OEM_6:      return kCodeRBracket;
        case VK_OEM_5:      return kCodeBackslash;
        case VK_OEM_1:      return kCodeSemicolon;
        case VK_OEM_7:      return kCodeApostrophe;
        case VK_OEM_3:      return kCodeGrave;
        case VK_OEM_COMMA:  return kCodeComma;
        case VK_OEM_PERIOD: return kCodePeriod;
        case VK_OEM_2:      return kCodeSlash;
        case VK_DIVIDE:     return kCodeKpDivide;
        case VK_MULTIPLY:   return kCodeKpMultiply;
        case VK_SUBTRACT:   return kCodeKpMinus;
        case VK_ADD:        return kCodeKpPlus;
        case VK_DECIMAL:    return kCodeKpPeriod;
        case VK_NUMPAD0:    return kCodeKp0;
        default: break;
    }
    if (wp >= 'A' && wp <= 'Z') return static_cast<uint16_t>(kCodeA + (wp - 'A'));
    if (wp >= '1' && wp <= '9') return static_cast<uint16_t>(kCode1 + (wp - '1'));
    if (wp == '0') return kCode0;
    if (wp >= VK_F1 && wp <= VK_F12) return static_cast<uint16_t>(kCodeF1 + (wp - VK_F1));
    if (wp >= VK_NUMPAD1 && wp <= VK_NUMPAD9) return static_cast<uint16_t>(kCodeKp1 + (wp - VK_NUMPAD1));
    return kCodeNone;
}

static LRESULT CALLBACK venide_win_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool rep = (lp & (1 << 30)) != 0;
            uint16_t code = win_vk_to_code(wp, lp);
            handle_key_event(code, true, rep);
            if (wp == VK_ESCAPE) return 0; /* Do not destroy RSX window on Escape */
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            handle_key_event(win_vk_to_code(wp, lp), false, false);
            if (wp == VK_ESCAPE) return 0;
            break;
        }
        case WM_CHAR:
            text_put(static_cast<char16_t>(wp));
            break;
        case WM_INPUT: {
            UINT sz = 0;
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, nullptr, &sz, sizeof(RAWINPUTHEADER)) == 0 &&
                sz > 0 && sz <= 256) {
                BYTE buf[256];
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, buf, &sz, sizeof(RAWINPUTHEADER)) == sz) {
                    const RAWINPUT* ri = reinterpret_cast<const RAWINPUT*>(buf);
                    if (ri->header.dwType == RIM_TYPEMOUSE &&
                        (ri->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0) {
                        handle_mouse_motion(static_cast<int>(ri->data.mouse.lLastX),
                                            static_cast<int>(ri->data.mouse.lLastY));
                    }
                }
            }
            break;
        }
        case WM_LBUTTONDOWN: handle_mouse_button(kCodeMouseLeft, true); break;
        case WM_LBUTTONUP:   handle_mouse_button(kCodeMouseLeft, false); break;
        case WM_RBUTTONDOWN: handle_mouse_button(kCodeMouseRight, true); break;
        case WM_RBUTTONUP:   handle_mouse_button(kCodeMouseRight, false); break;
        case WM_MBUTTONDOWN: handle_mouse_button(kCodeMouseMiddle, true); break;
        case WM_MBUTTONUP:   handle_mouse_button(kCodeMouseMiddle, false); break;
        case WM_XBUTTONDOWN:
            handle_mouse_button(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? kCodeMouseX1 : kCodeMouseX2, true);
            break;
        case WM_XBUTTONUP:
            handle_mouse_button(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? kCodeMouseX1 : kCodeMouseX2, false);
            break;
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            handle_mouse_wheel(delta > 0 ? 1 : (delta < 0 ? -1 : 0));
            break;
        }
        case WM_KILLFOCUS:
            handle_focus_change(false);
            break;
        case WM_SETFOCUS:
            handle_focus_change(true);
            break;
        default:
            break;
    }
    return CallWindowProcW(g_win_prev_proc, hwnd, msg, wp, lp);
}

static BOOL CALLBACK venide_find_thread_hwnd(HWND hwnd, LPARAM lp)
{
    if (!IsWindowVisible(hwnd)) return TRUE;
    *reinterpret_cast<HWND*>(lp) = hwnd;
    return FALSE;
}

static void platform_apply_capture_on_window_thread(bool want)
{
    if (!g_win_hwnd) return;
    if (want) {
        RECT r{};
        GetClientRect(g_win_hwnd, &r);
        POINT tl{ r.left, r.top }, br{ r.right, r.bottom };
        ClientToScreen(g_win_hwnd, &tl);
        ClientToScreen(g_win_hwnd, &br);
        RECT clip{ tl.x, tl.y, br.x, br.y };
        ClipCursor(&clip);
        while (ShowCursor(FALSE) >= 0) {}
    } else {
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {}
    }
    g_mouse_captured.store(want, std::memory_order_release);
    g_title_dirty.store(true);
}

static void platform_set_title(const std::string& utf8)
{
    if (!g_win_hwnd) return;
    std::wstring w(utf8.size() + 1, L'\0'); /* never more UTF-16 units than UTF-8 bytes */
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), static_cast<int>(w.size()));
    SetWindowTextW(g_win_hwnd, w.c_str());
}

/* An owned popup, not a child, which a flip-model swap chain may cover.
 * It never takes focus, so keys keep going to the game window. */
static HWND    g_win_overlay = nullptr;
static Overlay g_win_overlay_lines;

static void overlay_paint(HDC dc, const RECT& rc)
{
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, RGB(16, 20, 26));
    FillRect(dc, &rc, brush);
    SetDCBrushColor(dc, RGB(120, 130, 140));
    FrameRect(dc, &rc, brush);
    SetBkMode(dc, TRANSPARENT);
    for (const OverlayLine& l : g_win_overlay_lines) {
        const auto* text = reinterpret_cast<const wchar_t*>(l.text.c_str());
        const int   len  = static_cast<int>(l.text.size());
        const LONG  room = rc.right - 2 * MulDiv(kOverlayPad, rc.right, kOverlayW);
        int height = std::max(1, MulDiv(l.size, rc.bottom, kOverlayH));
        for (int pass = 0; pass < 2; ++pass) { /* a line too long for the panel shrinks to fit */
            HFONT font = CreateFontW(height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HGDIOBJ old = SelectObject(dc, font);
            SIZE sz{};
            GetTextExtentPoint32W(dc, text, len, &sz);
            const bool fits = sz.cx <= room;
            if (fits || pass == 1) {
                SetTextColor(dc, RGB(l.r, l.g, l.b));
                TextOutW(dc, (rc.right - sz.cx) / 2, MulDiv(l.middle, rc.bottom, kOverlayH) - sz.cy / 2, text, len);
            }
            SelectObject(dc, old);
            DeleteObject(font);
            if (fits) break;
            height = std::max(1, MulDiv(height, room, sz.cx));
        }
    }
}

static LRESULT CALLBACK overlay_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT; /* clicks go to the game */
    if (msg == WM_NCDESTROY) g_win_overlay = nullptr;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        overlay_paint(dc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* Keeps the panel centred while the game window moves or resizes. */
static void overlay_follow_window()
{
    if (!g_win_overlay || !IsWindowVisible(g_win_overlay)) return;
    RECT rc{};
    GetClientRect(g_win_hwnd, &rc);
    POINT mid{ rc.right / 2, rc.bottom / 2 };
    ClientToScreen(g_win_hwnd, &mid);
    const int w = std::min<int>(rc.right, MulDiv(rc.bottom, kOverlayW, kOverlayLines));
    const int h = MulDiv(w, kOverlayH, kOverlayW);
    RECT cur{};
    GetWindowRect(g_win_overlay, &cur);
    const RECT want{ mid.x - w / 2, mid.y - h / 2, mid.x - w / 2 + w, mid.y - h / 2 + h };
    if (!EqualRect(&cur, &want)) {
        SetWindowPos(g_win_overlay, nullptr, want.left, want.top, w, h, SWP_NOACTIVATE | SWP_NOZORDER);
    }
}

static void platform_show_overlay(const Overlay* o)
{
    if (!o) {
        if (g_win_overlay) ShowWindow(g_win_overlay, SW_HIDE);
        return;
    }
    if (!g_win_hwnd) return;
    if (!g_win_overlay) {
        WNDCLASSW wc{};
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = overlay_wndproc;
        wc.hInstance     = GetModuleHandleW(nullptr);
        wc.hCursor       = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        wc.lpszClassName = L"VenideTextOverlay";
        RegisterClassW(&wc);
        g_win_overlay = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"",
                                        WS_POPUP, 0, 0, 1, 1, g_win_hwnd, nullptr, wc.hInstance, nullptr);
        if (!g_win_overlay) return;
    }
    g_win_overlay_lines = *o;
    ShowWindow(g_win_overlay, SW_SHOWNOACTIVATE);
    overlay_follow_window();
    InvalidateRect(g_win_overlay, nullptr, FALSE);
}

#elif defined(__APPLE__)

static bool mac_app_active()
{
    Class cls = objc_getClass("NSApplication");
    if (!cls) return false;
    id app = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("sharedApplication"));
    return app && ((signed char (*)(id, SEL))objc_msgSend)(app, sel_registerName("isActive")) != 0;
}

static void mac_poll_host_state()
{
    bool active = mac_app_active();
    if (!active) {
        if (g_window_focused.exchange(false, std::memory_order_acq_rel)) {
            clear_all_inputs();
            request_capture(false);
        }
        return;
    }
    g_window_focused.store(true, std::memory_order_release);

    static const struct { uint16_t vk; uint16_t hid; } kMacKeys[] = {
        { 0, kCodeA }, { 1, kCodeS }, { 2, kCodeD }, { 3, kCodeF }, { 4, kCodeH },
        { 5, kCodeG }, { 6, kCodeZ }, { 7, kCodeX }, { 8, kCodeC }, { 9, kCodeV },
        { 11, kCodeB }, { 12, kCodeQ }, { 13, kCodeW }, { 14, kCodeE }, { 15, kCodeR },
        { 16, kCodeY }, { 17, kCodeT }, { 18, kCode1 }, { 19, kCode2 }, { 20, kCode3 },
        { 21, kCode4 }, { 22, kCode6 }, { 23, kCode5 }, { 24, kCodeEquals }, { 25, kCode9 },
        { 26, kCode7 }, { 27, kCodeMinus }, { 28, kCode8 }, { 29, kCode0 },
        { 30, kCodeRBracket }, { 31, kCodeO }, { 32, kCodeU }, { 33, kCodeLBracket },
        { 34, kCodeI }, { 35, kCodeP }, { 36, kCodeReturn }, { 37, kCodeL }, { 38, kCodeJ },
        { 39, kCodeApostrophe }, { 40, kCodeK }, { 41, kCodeSemicolon }, { 42, kCodeBackslash },
        { 43, kCodeComma }, { 44, kCodeSlash }, { 45, kCodeN }, { 46, kCodeM }, { 47, kCodePeriod },
        { 48, kCodeTab }, { 49, kCodeSpace }, { 50, kCodeGrave }, { 51, kCodeBackspace },
        { 53, kCodeEscape }, { 56, kCodeLShift }, { 58, kCodeLAlt }, { 59, kCodeLCtrl },
        { 60, kCodeRShift }, { 61, kCodeRAlt }, { 62, kCodeRCtrl },
        { 96, kCodeF5 }, { 97, kCodeF6 }, { 98, kCodeF7 }, { 99, kCodeF3 }, { 100, kCodeF8 },
        { 101, kCodeF9 }, { 103, kCodeF11 }, { 109, kCodeF10 }, { 111, kCodeF12 },
        { 117, kCodeDelete }, { 118, kCodeF4 }, { 120, kCodeF2 }, { 122, kCodeF1 },
        { 123, kCodeLeft }, { 124, kCodeRight }, { 125, kCodeDown }, { 126, kCodeUp },
    };
    for (const auto& k : kMacKeys) {
        bool down = CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, k.vk);
        bool prev = g_down[k.hid].load(std::memory_order_relaxed) != 0;
        if (down != prev) handle_key_event(k.hid, down, false);
    }

    static const struct { CGMouseButton mb; uint16_t code; } kMacButtons[] = {
        { kCGMouseButtonLeft, kCodeMouseLeft },
        { kCGMouseButtonRight, kCodeMouseRight },
        { kCGMouseButtonCenter, kCodeMouseMiddle },
    };
    for (const auto& b : kMacButtons) {
        bool down = CGEventSourceButtonState(kCGEventSourceStateCombinedSessionState, b.mb);
        bool prev = g_down[b.code].load(std::memory_order_relaxed) != 0;
        if (down != prev) handle_mouse_button(b.code, down);
    }

    int32_t dx = 0, dy = 0;
    CGGetLastMouseDelta(&dx, &dy);
    if (dx != 0 || dy != 0) handle_mouse_motion(dx, dy);
}

static void platform_apply_capture_on_window_thread(bool want)
{
    CGAssociateMouseAndMouseCursorPosition(want ? FALSE : TRUE);
    if (want) CGDisplayHideCursor(CGMainDisplayID());
    else      CGDisplayShowCursor(CGMainDisplayID());
    g_mouse_captured.store(want, std::memory_order_release);
}

static void platform_set_title(const std::string&) {}
static void platform_show_overlay(const Overlay*) {} /* shortcut: nothing drawn on macOS, typing is blind there; needs a Metal overlay */

#endif

} // namespace

/* ---------------------------------------------------------------------------
 * Public C API
 * -------------------------------------------------------------------------*/
extern "C" void venide_input_init(void)
{
    if (g_inited.exchange(true)) return;

    auto ini = load_settings_ini();
    apply_config_map(g_cfg, ini);

    /* Always disable engine/libs/input/cellPad.c's legacy hardcoded keyboard
     * fallback (Arrows + Z/X/A/S + Q/W) so it never collides with Venide's
     * configurable mouse & keyboard layer. */
#ifdef _WIN32
    _putenv_s("PAD_NO_KEYBOARD", "1");
#else
    setenv("PAD_NO_KEYBOARD", "1", 1);
#endif

    clear_all_inputs();

    const char* cap_str = (g_cfg.capture_mode == CaptureMode::Always) ? "always"
                        : (g_cfg.capture_mode == CaptureMode::Off)    ? "off"
                                                                      : "click";
    std::printf("[venide/input] KB+M %s (native_mouse_look=%s, capture=%s, sens=%d%%, invert=%s/%s, toggle=%s)\n",
                g_cfg.enabled ? "enabled" : "disabled",
                g_cfg.mouse_look ? "on" : "off",
                cap_str,
                g_cfg.sensitivity_pct,
                g_cfg.invert_x ? "X" : "-",
                g_cfg.invert_y ? "Y" : "-",
                key_name_of(g_cfg.binds[ACT_MOUSE_CAPTURE]));
}

extern "C" void venide_input_attach_window(const char* base_title)
{
    if (base_title && *base_title) g_base_title = base_title;

#if defined(VENIDE_INPUT_SDL2)
    g_sdl_window = SDL_GetKeyboardFocus();
    if (!g_sdl_window) g_sdl_window = SDL_GetMouseFocus();
    SDL_SetEventFilter(venide_sdl_event_filter, nullptr);
    g_window_attached.store(true);
#elif defined(_WIN32)
    HWND hwnd = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), venide_find_thread_hwnd, reinterpret_cast<LPARAM>(&hwnd));
    if (hwnd) {
        g_win_hwnd = hwnd;
        g_win_prev_proc = reinterpret_cast<WNDPROC>(
            /* W, not A: a Unicode subclass gets WM_CHAR as UTF-16 instead of the ANSI code page. */
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(venide_win_wndproc)));
        g_window_attached.store(true);
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; /* HID_USAGE_PAGE_GENERIC */
        rid.usUsage     = 0x02; /* HID_USAGE_GENERIC_MOUSE */
        rid.dwFlags     = 0;
        rid.hwndTarget  = hwnd;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
    }
#else
    g_window_attached.store(true);
#endif

    if (g_cfg.enabled && g_cfg.mouse_look && g_cfg.capture_mode == CaptureMode::Always) {
        request_capture(true);
    }
}

extern "C" void venide_input_frame_tick(void)
{
#if defined(__APPLE__)
    if (g_cfg.enabled) mac_poll_host_state();
#endif

    if (g_capture_dirty.exchange(false, std::memory_order_acq_rel)) {
        bool want = g_want_capture.load(std::memory_order_acquire);
        if (want != g_mouse_captured.load(std::memory_order_acquire)) {
            platform_apply_capture_on_window_thread(want);
        }
    }
    if (g_title_dirty.exchange(false)) platform_set_title(current_title());
    if (g_text_dirty.exchange(false)) {
        std::optional<Overlay> o;
        {
            std::lock_guard<std::mutex> lk(g_text_mu);
            if (g_text_state.load() == VENIDE_TEXT_TYPING) o = make_overlay_locked();
        }
        platform_show_overlay(o ? &*o : nullptr);
    }
#if defined(_WIN32)
    overlay_follow_window();
#endif
}

extern "C" int venide_input_text_begin(const uint16_t* prompt, const uint16_t* initial, uint32_t limit)
{
    if (!g_window_attached.load()) return 0; /* headless: nobody could type */
    std::lock_guard<std::mutex> lk(g_text_mu);
    g_text.clear();
    g_text_prompt.clear();
    for (; prompt && *prompt; ++prompt) g_text_prompt.push_back(static_cast<char16_t>(*prompt));
    for (; initial && *initial && g_text.size() < limit; ++initial) g_text.push_back(static_cast<char16_t>(*initial));
    g_text_limit = limit;
    g_text_pad.store(0xFFFFu); /* the button that opened the entry is still held */
    g_text_state.store(VENIDE_TEXT_TYPING);
    g_text_dirty.store(true);
    return 1;
}

extern "C" int venide_input_text_state(void)
{
    return g_text_state.load();
}

extern "C" void venide_input_text_cancel(void)
{
    int typing = VENIDE_TEXT_TYPING;
    g_text_state.compare_exchange_strong(typing, VENIDE_TEXT_CANCELLED);
}

extern "C" uint32_t venide_input_text_end(uint16_t* out, uint32_t cap)
{
    uint32_t n = 0;
    {
        std::lock_guard<std::mutex> lk(g_text_mu);
        if (g_text_state.load() == VENIDE_TEXT_OK) {
            for (; out && n < cap && n < g_text.size(); ++n) out[n] = g_text[n];
        }
        g_text.clear();
        g_text_state.store(VENIDE_TEXT_IDLE);
        g_text_dirty.store(true);
    }
    clear_all_inputs(); /* the Enter that confirmed must not land on a pad bind */
    return n;
}

extern "C" void venide_input_flush_kb(void)
{
    std::vector<KbEvent> batch;
    {
        std::lock_guard<std::mutex> lk(g_kb_mu);
        if (g_kb_queue.empty()) return;
        batch.swap(g_kb_queue);
    }
    for (const auto& ev : batch) {
        cellKb_keyEvent(0, ev.code, ev.pressed);
    }
}

extern "C" int venide_input_consume_mouse_yaw(float* out_dyaw_rad)
{
    if (out_dyaw_rad) *out_dyaw_rad = 0.0f;
    const int dx = g_mouse_dx.exchange(0, std::memory_order_acq_rel);
    if (!g_cfg.enabled || !g_cfg.mouse_look ||
        !g_window_focused.load(std::memory_order_acquire)) {
        return 0;
    }

    const uint64_t t_ms = now_ms();
    const uint64_t prev_ms = g_last_yaw_consume_ms.exchange(t_ms, std::memory_order_acq_rel);
    if (prev_ms == 0 || t_ms < prev_ms || (t_ms - prev_ms) > kCameraStaleMs) {
        return 0;
    }
    if (dx == 0) return 0;

    float dyaw = 0.0f, unused_pitch = 0.0f;
    compute_mouse_camera_rad(dx, 0, g_cfg, dyaw, unused_pitch);
    if (out_dyaw_rad) *out_dyaw_rad = dyaw;
    return dyaw != 0.0f ? 1 : 0;
}

extern "C" int venide_input_consume_mouse_pitch(float* out_dpitch_rad)
{
    if (out_dpitch_rad) *out_dpitch_rad = 0.0f;
    const int dy = g_mouse_dy.exchange(0, std::memory_order_acq_rel);
    if (!g_cfg.enabled || !g_cfg.mouse_look ||
        !g_window_focused.load(std::memory_order_acquire)) {
        return 0;
    }

    const uint64_t t_ms = now_ms();
    const uint64_t prev_ms = g_last_pitch_consume_ms.exchange(t_ms, std::memory_order_acq_rel);
    if (prev_ms == 0 || t_ms < prev_ms || (t_ms - prev_ms) > kCameraStaleMs) {
        return 0;
    }
    if (dy == 0) return 0;

    float unused_yaw = 0.0f, dpitch = 0.0f;
    compute_mouse_camera_rad(0, dy, g_cfg, unused_yaw, dpitch);
    if (out_dpitch_rad) *out_dpitch_rad = dpitch;
    return dpitch != 0.0f ? 1 : 0;
}

extern "C" void venide_input_merge_pad(uint32_t data_ea, int32_t len)
{
    if (!data_ea || !vm_base) return;
    const uint32_t digital = data_ea + 4u + kOffDigital1 * 2u;
    static uint16_t held = 0; /* len 0 means nothing changed since the last report */
    if (len > 0) held = static_cast<uint16_t>((guest_r16(digital) & 0xFFu) | (guest_r16(digital + 2u) << 8));
    if (text_pad(held, now_ms())) {
        if (len > 0) { guest_w16(digital, 0); guest_w16(digital + 2u, 0); }
        return;
    }
    if (!g_cfg.enabled || len <= 0) return;
    if (!g_window_focused.load(std::memory_order_acquire)) return;

    const uint64_t t_ms = now_ms();
    auto active = [&](ActionId a) -> bool {
        return is_code_active(g_cfg.binds[a], t_ms);
    };

    /* 1. Digital buttons */
    uint16_t kb_btns = 0;
    if (active(ACT_SELECT))   kb_btns |= kPadSelect;
    if (active(ACT_L3))       kb_btns |= kPadL3;
    if (active(ACT_R3))       kb_btns |= kPadR3;
    if (active(ACT_START))    kb_btns |= kPadStart;
    if (active(ACT_DPAD_UP))    kb_btns |= kPadUp;
    if (active(ACT_DPAD_RIGHT)) kb_btns |= kPadRight;
    if (active(ACT_DPAD_DOWN))  kb_btns |= kPadDown;
    if (active(ACT_DPAD_LEFT))  kb_btns |= kPadLeft;
    if (active(ACT_L2))       kb_btns |= kPadL2;
    if (active(ACT_R2))       kb_btns |= kPadR2;
    if (active(ACT_L1))       kb_btns |= kPadL1;
    if (active(ACT_R1))       kb_btns |= kPadR1;
    if (active(ACT_TRIANGLE)) kb_btns |= kPadTriangle;
    if (active(ACT_CIRCLE))   kb_btns |= kPadCircle;
    if (active(ACT_CROSS))    kb_btns |= kPadCross;
    if (active(ACT_SQUARE))   kb_btns |= kPadSquare;

    /* Menu convenience: if Return or Backspace aren't bound to another action,
     * let them act as Cross (Confirm) and Circle (Cancel) in menus. Ignore
     * Alt+Enter so fullscreen toggle never presses Confirm. */
    const bool alt_held = is_code_active(kCodeLAlt, t_ms) || is_code_active(kCodeRAlt, t_ms);
    if (!alt_held && !is_code_bound_anywhere(kCodeReturn) && is_code_active(kCodeReturn, t_ms)) {
        kb_btns |= kPadCross;
    }
    if (!is_code_bound_anywhere(kCodeBackspace) && is_code_active(kCodeBackspace, t_ms)) {
        kb_btns |= kPadCircle;
    }

    uint16_t d1 = guest_r16(data_ea + 4u + kOffDigital1 * 2u);
    uint16_t d2 = guest_r16(data_ea + 4u + kOffDigital2 * 2u);
    d1 = static_cast<uint16_t>(d1 | (kb_btns & 0xFFu));
    d2 = static_cast<uint16_t>(d2 | ((kb_btns >> 8) & 0xFFu));
    guest_w16(data_ea + 4u + kOffDigital1 * 2u, d1);
    guest_w16(data_ea + 4u + kOffDigital2 * 2u, d2);

    /* 2. Left Analog Stick (WASD), yielding to physical gamepad if deflected. */
    constexpr int kPadStickDeadzone = 18;
    int phys_lx = static_cast<int>(guest_r16(data_ea + 4u + kOffAnalogLeftX * 2u));
    int phys_ly = static_cast<int>(guest_r16(data_ea + 4u + kOffAnalogLeftY * 2u));
    bool phys_l_active = (std::abs(phys_lx - 128) > kPadStickDeadzone) ||
                         (std::abs(phys_ly - 128) > kPadStickDeadzone);
    if (!phys_l_active) {
        int mx = (active(ACT_MOVE_RIGHT) ? 1 : 0) - (active(ACT_MOVE_LEFT) ? 1 : 0);
        int my = (active(ACT_MOVE_DOWN)  ? 1 : 0) - (active(ACT_MOVE_UP)   ? 1 : 0);
        if (mx != 0 || my != 0) {
            float fx = static_cast<float>(mx);
            float fy = static_cast<float>(my);
            if (mx != 0 && my != 0) {
                /* Normalize diagonal so AC movement speed matches a circular stick. */
                constexpr float kInvSqrt2 = 0.70710678f;
                fx *= kInvSqrt2;
                fy *= kInvSqrt2;
            }
            uint8_t lx = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(128.0f + fx * 127.0f)), 0, 255));
            uint8_t ly = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(128.0f + fy * 127.0f)), 0, 255));
            guest_w16(data_ea + 4u + kOffAnalogLeftX * 2u, lx);
            guest_w16(data_ea + 4u + kOffAnalogLeftY * 2u, ly);
        }
    }

    /* 3. Right Analog Stick: physical gamepad + optional keyboard camera keys.
     *    Mouse camera movement is NOT emulated through the right stick; it is
     *    consumed directly in radians by per-game native camera hooks. */
    int phys_rx = static_cast<int>(guest_r16(data_ea + 4u + kOffAnalogRightX * 2u));
    int phys_ry = static_cast<int>(guest_r16(data_ea + 4u + kOffAnalogRightY * 2u));
    bool phys_r_active = (std::abs(phys_rx - 128) > kPadStickDeadzone) ||
                         (std::abs(phys_ry - 128) > kPadStickDeadzone);
    if (!phys_r_active) {
        int cx = (active(ACT_CAM_RIGHT) ? 1 : 0) - (active(ACT_CAM_LEFT) ? 1 : 0);
        int cy = (active(ACT_CAM_DOWN)  ? 1 : 0) - (active(ACT_CAM_UP)   ? 1 : 0);
        if (cx != 0 || cy != 0) {
            uint8_t rx = static_cast<uint8_t>(cx < 0 ? 0 : (cx > 0 ? 255 : 128));
            uint8_t ry = static_cast<uint8_t>(cy < 0 ? 0 : (cy > 0 ? 255 : 128));
            guest_w16(data_ea + 4u + kOffAnalogRightX * 2u, rx);
            guest_w16(data_ea + 4u + kOffAnalogRightY * 2u, ry);
        }
    }

    /* 4. Pressure-sensitive words (PRESS_ON mode: len >= 24) */
    if (len >= 24 && kb_btns != 0) {
        static constexpr struct { uint16_t mask; uint32_t off; } kPressMap[] = {
            { kPadRight,    kOffPressRight    },
            { kPadLeft,     kOffPressLeft     },
            { kPadUp,       kOffPressUp       },
            { kPadDown,     kOffPressDown     },
            { kPadTriangle, kOffPressTriangle },
            { kPadCircle,   kOffPressCircle   },
            { kPadCross,    kOffPressCross    },
            { kPadSquare,   kOffPressSquare   },
            { kPadL1,       kOffPressL1       },
            { kPadR1,       kOffPressR1       },
            { kPadL2,       kOffPressL2       },
            { kPadR2,       kOffPressR2       },
        };
        for (const auto& pm : kPressMap) {
            if (kb_btns & pm.mask) {
                guest_w16(data_ea + 4u + pm.off * 2u, 255);
            }
        }
    }
}

#ifdef VENIDE_INPUT_TESTING
/* Expose internal helpers cleanly for unit tests without polluting runtime ABI. */
namespace venide_input_test {
using ::ActionId;
using ::CaptureMode;
using ::InputConfig;
using ::apply_config_map;
using ::clear_all_inputs;
using ::compute_mouse_camera_rad;
using ::g_cfg;
using ::g_last_pitch_consume_ms;
using ::g_last_yaw_consume_ms;
using ::g_mouse_captured;
using ::g_want_capture;
using ::g_window_focused;
using ::handle_focus_change;
using ::handle_key_event;
using ::handle_mouse_button;
using ::handle_mouse_motion;
using ::handle_mouse_wheel;
using ::kBaseRadPerCount;
using ::key_name_of;
using ::now_ms;
using ::parse_key_name;
} // namespace venide_input_test
#endif
