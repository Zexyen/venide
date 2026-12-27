/*
 * Armored Core: Verdict Day (BLUS31194) per-game descriptor, hooks, and overrides.
 *
 * Native Mouse Camera Architecture (BLUS31194 Update 01.02):
 *   Mouse deltas are applied directly in radians to ACVD's camera and AC yaw
 *   controllers rather than emulating the DualShock 3 right analog stick:
 *
 *   1. Player identification:
 *      - AcPadOperator::Update (0x00A85D38, vtable 0x01CC96D8 +0x08) only
 *        executes for the local human player and holds the player's
 *        AcController* at *(this + 0x0C) (whose AcInputPacket* lives at
 *        *(ac_ctrl + 0x08), returned by AcController::vtable[+0x0C]).
 *      - AcComponentFactory::{CreateAcMoveController, CreateAcCameraAngleCtrl}
 *        (0x00ADE140, 0x00ADE3F4) pair each spawned AC's AcCameraAngleCtrl*
 *        with its AcMoveController* from the same factory so AI/enemy ACs are
 *        never affected.
 *
 *   2. Normal combat camera:
 *      - AcCameraAngleCtrl::Update (0x00B488C8, vtable 0x01CCDE30 +0x00):
 *        in ACVD the pitch AngleAxis sub-object lives at *(this + 0x04) (size
 *        0x58). Adds dpitch_rad directly to *(this + 0x04), clamped to
 *        [*(this + 0x54), *(this + 0x50)], clearing pitch velocity (+0x08)
 *        and auto-return mode (+0x20).
 *      - AcMoveController::Update (0x00A9227C, vtable 0x01CC98A0 +0x0C,
 *        sret in r3, this in r4): adds dyaw_rad / (dt * 60.0f) to the
 *        per-60Hz yaw delta *(this + 0x1CC) before original Update() multiplies
 *        by (dt * 60.0f) and rotates the AC orientation. Bypasses right-stick
 *        turn-rate caps cleanly.
 *
 *   3. Sniper / Ready-Position mode:
 *      - SnipeCameraAngleCtrl::Update (0x00C5AE10, vtable 0x01CDC028 +0x00):
 *        adds dyaw_rad directly to *(this + 0x18) (clamped to [-max_yaw,
 *        +max_yaw] via spec = *(this + 0x10), spec + 0x58) and dpitch_rad
 *        directly to *(this + 0x1C) (clamped to [spec + 0x5C, spec + 0x60]),
 *        pausing AcMoveController yaw consumption while sniper mode is active.
 *
 * Arbitrary frame-rate support & framerate-coupled logic decoupling for
 * ACVD BLUS31194 Update 01.02 (Dantelion2):
 *
 *  1. DLDefaultFlipController_Ps3Gcm::Initialize (0x01493C74),
 *     DLDefaultFlipController_Ps3Gcm::SetFlipMode (0x01493B68), and
 *     DLDefaultFlipController_Ps3Gcm::WaitVBlank (0x01493B28):
 *     Same Dantelion2 unlocked flip mode (mode = 5: vblank_interval = 0,
 *     cellGcmSetFlipMode(3) HSYNC_WITH_NOISE) as ACV. When VENIDE_FPS_LIMIT is
 *     set to anything other than "native", forces mode = 5 and paces WaitVBlank
 *     via steady_clock hybrid sleep+yield for cellGcmGetFlipPeriodNs() (or
 *     returns immediately when uncapped).
 *
 *  2. WorldImpl::Update (0x00A62440, virtual):
 *     Clamps incoming dt (fpr[1]) to [1e-4f, 0.1f] to prevent 1/dt NaN/Inf on
 *     sub-millisecond frames and tracks smoothed dt for frame-window scaling.
 *     (Note: ACVD's SDK 4.20 GCC merges float constants into shared .sdata2 TOC
 *     slots, so shared constant-pool entries are intentionally left untouched.)
 *
 *  3. func_01103B00 (virtual, ACVD equivalent of ACV func_00D81750):
 *     Scales its 5-frame App->frame_count (+0x4) grace window proportionally
 *     with frame rate so the window remains ~166.7 ms instead of shrinking at
 *     high FPS.
 *
 *  4. AppPad::Update (0x00F8B268) menu key repeat:
 *     Rewrites its delay (0x01DF5590) and interval (0x01DF5594) frame counts
 *     each frame, so held buttons scroll menus at the PS3's pace (menu_repeat.h).
 */
#include "menu_repeat.h"
#include "venide_game_info.h"
#include "venide_input.h"

#define PPU_NO_INLINE_LOADS
#include "ppu_recomp.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

extern "C" {
extern uint8_t* vm_base;
typedef void (*ppu_fn)(ppu_context*);
void     ppu_register_function(uint64_t addr, ppu_fn fn);
uint64_t cellGcmGetFlipPeriodNs(void);
}

namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

/* BLUS31194 Update 01.02 virtual method addresses. */
constexpr uint32_t kAddrPadOpUpdate      = 0x00A85D38u;
constexpr uint32_t kAddrAcMoveCtrlUpdate = 0x00A9227Cu;
constexpr uint32_t kAddrCreateAcMoveCtrl = 0x00ADE140u;
constexpr uint32_t kAddrCreateAcCamAngle = 0x00ADE3F4u;
constexpr uint32_t kAddrAcCamAngleUpdate = 0x00B488C8u;
constexpr uint32_t kAddrSnipeCamUpdate   = 0x00C5AE10u;

/* Known vtable anchors in BLUS31194 01.02 data segment for build verification. */
constexpr uint32_t kVtPadOperator        = 0x01CC96D8u;
constexpr uint32_t kVtAcMoveController   = 0x01CC98A0u;
constexpr uint32_t kVtAcCameraAngleCtrl  = 0x01CCDE30u;
constexpr uint32_t kVtSnipeCameraAngle   = 0x01CDC028u;

static ppu_fn g_orig_pad_op_update      = nullptr;
static ppu_fn g_orig_ac_move_update     = nullptr;
static ppu_fn g_orig_create_ac_move     = nullptr;
static ppu_fn g_orig_create_ac_cam      = nullptr;
static ppu_fn g_orig_ac_cam_update      = nullptr;
static ppu_fn g_orig_snipe_cam_update   = nullptr;

/* Player AC tracking state. */
static std::atomic<uint32_t> g_player_ac_ctrl{0};
static std::atomic<uint32_t> g_player_input_packet{0};
static std::atomic<uint32_t> g_player_cam_ctrl{0};
static std::atomic<uint32_t> g_player_move_ctrl{0};
static std::atomic<uint64_t> g_snipe_active_until_ms{0};

struct SpawnRecord {
    uint32_t factory = 0;
    uint32_t spec    = 0;
    uint32_t obj     = 0;
    uint64_t seq     = 0;
};

constexpr size_t kSpawnHistorySize = 32;
static std::mutex  g_spawn_mu;
static SpawnRecord g_move_spawns[kSpawnHistorySize];
static size_t      g_move_spawn_idx = 0;
static SpawnRecord g_cam_spawns[kSpawnHistorySize];
static size_t      g_cam_spawn_idx = 0;
static uint64_t    g_spawn_seq = 0;

static inline uint32_t guest_r32(uint32_t ea)
{
    if (!ea || !vm_base) return 0;
    const uint8_t* p = vm_base + ea;
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8)  |
           static_cast<uint32_t>(p[3]);
}

static inline void guest_w32(uint32_t ea, uint32_t v)
{
    if (!ea || !vm_base) return;
    uint8_t* p = vm_base + ea;
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<uint8_t>(v & 0xFFu);
}

static inline float guest_rf32(uint32_t ea)
{
    uint32_t bits = guest_r32(ea);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

static inline void guest_wf32(uint32_t ea, float f)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    guest_w32(ea, bits);
}

static uint64_t now_ms()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

static ppu_fn find_lifted_fn(uint32_t addr)
{
    for (uint64_t i = 0; i < function_table_count; ++i) {
        if (function_table[i].addr == addr) {
            return function_table[i].func;
        }
    }
    return nullptr;
}

static bool verify_vtable_slot(uint32_t vtable_ea, uint32_t slot_off, uint32_t expected_fn)
{
    uint32_t opd = guest_r32(vtable_ea + slot_off);
    if (opd < 0x01D00000u || opd > 0x02200000u) return false;
    return guest_r32(opd) == expected_fn;
}

static bool is_player_ac_ctrl(uint32_t ac_ctrl_ea)
{
    if (!ac_ctrl_ea) return false;
    const uint32_t player_ctrl = g_player_ac_ctrl.load(std::memory_order_acquire);
    if (player_ctrl && ac_ctrl_ea == player_ctrl) return true;
    const uint32_t player_pkt = g_player_input_packet.load(std::memory_order_acquire);
    if (!player_pkt) return false;
    return guest_r32(ac_ctrl_ea + 0x08u) == player_pkt;
}

static uint32_t resolve_move_ctrl_for_cam(uint32_t cam_ctrl)
{
    std::lock_guard<std::mutex> lk(g_spawn_mu);
    const SpawnRecord* cam = nullptr;
    for (const auto& r : g_cam_spawns) {
        if (r.obj == cam_ctrl && (!cam || r.seq > cam->seq)) {
            cam = &r;
        }
    }
    if (!cam) return 0;

    auto seq_dist = [](uint64_t a, uint64_t b) -> uint64_t {
        return a >= b ? (a - b) : (b - a);
    };

    /* CreateAcCameraAngleCtrl does not receive the AC spec pointer in r4, so
     * pair with the closest AcMoveController created by the same factory. */
    const SpawnRecord* best = nullptr;
    uint64_t best_d = UINT64_MAX;
    for (const auto& m : g_move_spawns) {
        if (!m.obj || m.factory != cam->factory) continue;
        uint64_t d = seq_dist(m.seq, cam->seq);
        if (d <= 8 && d < best_d) {
            best = &m;
            best_d = d;
        }
    }
    return best ? best->obj : 0;
}

/* ---------------------------------------------------------------------------
 * Virtual method hooks (Native Mouse Camera)
 * -------------------------------------------------------------------------*/
static void hook_pad_op_update(ppu_context* ctx)
{
    uint32_t pad_op = static_cast<uint32_t>(ctx->gpr[3]);
    if (pad_op) {
        uint32_t ac_ctrl = guest_r32(pad_op + 0x0Cu);
        if (ac_ctrl) {
            g_player_ac_ctrl.store(ac_ctrl, std::memory_order_release);
            uint32_t pkt = guest_r32(ac_ctrl + 0x08u);
            if (pkt) g_player_input_packet.store(pkt, std::memory_order_release);
        }
    }
    g_orig_pad_op_update(ctx);
}

static void hook_create_ac_move(ppu_context* ctx)
{
    const uint32_t factory = static_cast<uint32_t>(ctx->gpr[3]);
    const uint32_t spec    = static_cast<uint32_t>(ctx->gpr[4]);
    g_orig_create_ac_move(ctx);
    const uint32_t move_ctrl = static_cast<uint32_t>(ctx->gpr[3]);
    if (move_ctrl) {
        std::lock_guard<std::mutex> lk(g_spawn_mu);
        g_move_spawns[g_move_spawn_idx++ % kSpawnHistorySize] = {
            factory, spec, move_ctrl, ++g_spawn_seq
        };
    }
}

static void hook_create_ac_cam(ppu_context* ctx)
{
    const uint32_t factory = static_cast<uint32_t>(ctx->gpr[3]);
    g_orig_create_ac_cam(ctx);
    const uint32_t cam_ctrl = static_cast<uint32_t>(ctx->gpr[3]);
    if (cam_ctrl) {
        std::lock_guard<std::mutex> lk(g_spawn_mu);
        g_cam_spawns[g_cam_spawn_idx++ % kSpawnHistorySize] = {
            factory, 0u, cam_ctrl, ++g_spawn_seq
        };
    }
}

static void hook_ac_cam_angle_update(ppu_context* ctx)
{
    const uint32_t cam_ctrl = static_cast<uint32_t>(ctx->gpr[3]);
    const uint32_t ac_ctrl  = static_cast<uint32_t>(ctx->gpr[4]);

    g_orig_ac_cam_update(ctx);

    if (!cam_ctrl || !is_player_ac_ctrl(ac_ctrl)) return;

    /* Normal combat camera is active -> immediately yield yaw back from sniper. */
    g_snipe_active_until_ms.store(0, std::memory_order_release);

    if (g_player_cam_ctrl.load(std::memory_order_acquire) != cam_ctrl ||
        g_player_move_ctrl.load(std::memory_order_acquire) == 0) {
        uint32_t move_ctrl = resolve_move_ctrl_for_cam(cam_ctrl);
        if (move_ctrl) {
            g_player_move_ctrl.store(move_ctrl, std::memory_order_release);
            g_player_cam_ctrl.store(cam_ctrl, std::memory_order_release);
        }
    }

    float dpitch_rad = 0.0f;
    if (venide_input_consume_mouse_pitch(&dpitch_rad) && std::isfinite(dpitch_rad)) {
        /* ACVD pitch AngleAxis lives at cam_ctrl + 0x04:
         *   +0x04 pitch (rad), +0x08 pitch vel, +0x20 auto-return,
         *   +0x50 max_pitch,   +0x54 min_pitch. */
        float pitch     = guest_rf32(cam_ctrl + 0x04u);
        float max_pitch = guest_rf32(cam_ctrl + 0x50u);
        float min_pitch = guest_rf32(cam_ctrl + 0x54u);
        if (std::isfinite(pitch)) {
            pitch += dpitch_rad;
            if (std::isfinite(min_pitch) && std::isfinite(max_pitch) && min_pitch <= max_pitch) {
                pitch = std::clamp(pitch, min_pitch, max_pitch);
            }
            guest_wf32(cam_ctrl + 0x04u, pitch);
            guest_wf32(cam_ctrl + 0x08u, 0.0f); /* clear pitch momentum */
            guest_w32(cam_ctrl + 0x20u, 0u);    /* cancel auto-center return */
        }
    }
}

static void hook_ac_move_ctrl_update(ppu_context* ctx)
{
    /* PowerPC SysV struct-return ABI: r3 = sret buffer, r4 = AcMoveController*. */
    const uint32_t move_ctrl = static_cast<uint32_t>(ctx->gpr[4]);

    if (move_ctrl &&
        move_ctrl == g_player_move_ctrl.load(std::memory_order_acquire) &&
        now_ms() >= g_snipe_active_until_ms.load(std::memory_order_acquire)) {
        const float dt = guest_rf32(move_ctrl + 0x1ECu);
        if (std::isfinite(dt) && dt >= 1e-4f && dt <= 0.5f) {
            float dyaw_rad = 0.0f;
            if (venide_input_consume_mouse_yaw(&dyaw_rad) && std::isfinite(dyaw_rad)) {
                /* AcMoveController::Update scales *(this + 0x1CC) by (dt * 60.0f)
                 * and applies yaw rotation to the AC orientation. */
                const float scale = dt * 60.0f;
                const float cur_y = guest_rf32(move_ctrl + 0x1CCu);
                if (std::isfinite(cur_y)) {
                    guest_wf32(move_ctrl + 0x1CCu, cur_y + (dyaw_rad / scale));
                }
            }
        }
    }

    g_orig_ac_move_update(ctx);
}

static void hook_snipe_cam_update(ppu_context* ctx)
{
    const uint32_t snipe_ctrl = static_cast<uint32_t>(ctx->gpr[3]);
    const uint32_t ac_ctrl    = static_cast<uint32_t>(ctx->gpr[4]);

    g_orig_snipe_cam_update(ctx);

    if (!snipe_ctrl || !is_player_ac_ctrl(ac_ctrl)) return;

    /* Keep AcMoveController from stealing yaw while sniper/ready mode is active. */
    g_snipe_active_until_ms.store(now_ms() + 60ull, std::memory_order_release);

    const uint32_t spec = guest_r32(snipe_ctrl + 0x10u);

    float dyaw_rad = 0.0f;
    if (venide_input_consume_mouse_yaw(&dyaw_rad) && std::isfinite(dyaw_rad)) {
        float yaw = guest_rf32(snipe_ctrl + 0x18u);
        if (std::isfinite(yaw)) {
            yaw += dyaw_rad;
            if (spec) {
                const float max_yaw = guest_rf32(spec + 0x58u) * kDegToRad;
                if (std::isfinite(max_yaw) && max_yaw > 0.0f) {
                    yaw = std::clamp(yaw, -max_yaw, max_yaw);
                }
            }
            guest_wf32(snipe_ctrl + 0x18u, yaw);
        }
    }

    float dpitch_rad = 0.0f;
    if (venide_input_consume_mouse_pitch(&dpitch_rad) && std::isfinite(dpitch_rad)) {
        float pitch = guest_rf32(snipe_ctrl + 0x1Cu);
        if (std::isfinite(pitch)) {
            pitch += dpitch_rad;
            if (spec) {
                const float min_pitch = guest_rf32(spec + 0x5Cu) * kDegToRad;
                const float max_pitch = guest_rf32(spec + 0x60u) * kDegToRad;
                if (std::isfinite(min_pitch) && std::isfinite(max_pitch) && min_pitch <= max_pitch) {
                    pitch = std::clamp(pitch, min_pitch, max_pitch);
                }
            }
            guest_wf32(snipe_ctrl + 0x1Cu, pitch);
        }
    }
}

/* Verified ACVD BLUS31194 Update 01.02 FPS & logic-decoupling guest addresses */
constexpr uint32_t kAcvdFlipCtrlVtable     = 0x01CFEDF8u;
constexpr uint32_t kAcvdFlipSetModeOpd     = 0x01D844F8u;
constexpr uint32_t kAcvdFlipInitAddr       = 0x01493C74u;
constexpr uint32_t kAcvdFlipSetModeAddr    = 0x01493B68u;
constexpr uint32_t kAcvdFlipWaitVBlankAddr = 0x01493B28u;
constexpr uint32_t kAcvdWorldUpdateAddr    = 0x00A62440u;
constexpr uint32_t kAcvdFrameWindowAddr    = 0x01103B00u;

/* AppPad::Update's menu repeat counts, in frames (their only reader) */
constexpr uint32_t kRepeatDelayEa         = 0x01DF5590u;
constexpr uint32_t kRepeatIntervalEa      = 0x01DF5594u;
constexpr uint32_t kRepeatDelayOrig       = 15u;
constexpr uint32_t kRepeatIntervalOrig    = 5u;

constexpr uint32_t kDantelionFlipUnlocked  = 5u;

bool g_acvd_unlock_fps     = false;
bool g_acvd_decouple_logic = true;
bool g_acvd_patch_repeat   = false;

/* VBlanks the game wants each frame held for: 1 in menus, 2 in 3D gameplay. */
std::atomic<uint32_t> g_acvd_native_vblanks{1};

std::atomic<double> g_acvd_smooth_dt{1.0 / 30.0};

bool env_wants_unlock_fps()
{
    const char* e = std::getenv("VENIDE_FPS_LIMIT");
    if (!e || !*e) e = std::getenv("PS3RECOMP_FPS_LIMIT");
    if (!e || !*e) return false;
    if (!std::strcmp(e, "native") || !std::strcmp(e, "default")) return false;
    if (!std::strcmp(e, "unlimited") || !std::strcmp(e, "uncapped") || !std::strcmp(e, "0"))
        return true;
    char* end = nullptr;
    long v = std::strtol(e, &end, 10);
    return (end && end != e && v > 0 && v <= 10000);
}

bool env_wants_decouple_logic()
{
    const char* e = std::getenv("VENIDE_DECOUPLE_LOGIC");
    if (!e || !*e) return true;
    return !(e[0] == '0' && e[1] == '\0') && std::strcmp(e, "off") != 0 &&
           std::strcmp(e, "false") != 0;
}

bool verify_acvd_0102_signatures()
{
    if (vm_read32(kAcvdFlipCtrlVtable + 0x10u) != kAcvdFlipSetModeOpd) return false;
    if (vm_read32(kAcvdFlipSetModeOpd) != kAcvdFlipSetModeAddr) return false;
    return true;
}

void acvd_hook_flip_set_mode(ppu_context* ctx)
{
    static int s_log_count = 0;
    const uint32_t req = static_cast<uint32_t>(ctx->gpr[4]);
    if (req != kDantelionFlipUnlocked)
        g_acvd_native_vblanks.store(req >= 2 && req <= 4 ? req : 1, std::memory_order_relaxed);
    if (g_acvd_unlock_fps && req != kDantelionFlipUnlocked) {
        if (s_log_count < 8) {
            std::fprintf(stderr,
                "[acvd/fps] DLDefaultFlipController::SetFlipMode(%u -> %u unlocked)\n",
                req, kDantelionFlipUnlocked);
            s_log_count++;
        }
        ctx->gpr[4] = kDantelionFlipUnlocked;
    }
    func_01493B68(ctx);
}

void acvd_hook_flip_init(ppu_context* ctx)
{
    const uint64_t self_ea = ctx->gpr[3];
    func_01493C74(ctx);
    if (g_acvd_unlock_fps && ctx->gpr[3] != 0) {
        const uint64_t saved_ret = ctx->gpr[3];
        const uint64_t saved_lr  = ctx->lr;
        const uint64_t saved_r2  = ctx->gpr[2];
        ctx->gpr[3] = self_ea;
        ctx->gpr[4] = kDantelionFlipUnlocked;
        func_01493B68(ctx);
        ctx->gpr[3] = saved_ret;
        ctx->lr     = saved_lr;
        ctx->gpr[2] = saved_r2;
        std::fprintf(stderr,
            "[acvd/fps] DLDefaultFlipController initialized in unlocked mode (5)\n");
    }
}

void acvd_hook_wait_vblank(ppu_context* ctx)
{
    if (!g_acvd_unlock_fps) {
        func_01493B28(ctx);
        return;
    }

    if (g_acvd_patch_repeat) {
        static thread_local MenuRepeat s_repeat;
        const uint32_t vblanks = g_acvd_native_vblanks.load(std::memory_order_relaxed);
        s_repeat.tick(MenuRepeat::clock::now());
        vm_write32(kRepeatDelayEa,    s_repeat.frames(kRepeatDelayOrig, vblanks));
        vm_write32(kRepeatIntervalEa, s_repeat.frames(kRepeatIntervalOrig, vblanks));
    }

    const uint64_t period_ns = cellGcmGetFlipPeriodNs();
    if (period_ns == 0) return;

    using clock = std::chrono::steady_clock;
    static thread_local bool s_init = false;
    static thread_local clock::time_point s_next{};

    const auto period = std::chrono::nanoseconds(period_ns);
    const auto now    = clock::now();
    if (!s_init) {
        s_next = now + period;
        s_init = true;
        return;
    }

    if (now < s_next) {
        const auto spin_margin = std::chrono::microseconds(250);
        if (s_next - now > spin_margin) {
            std::this_thread::sleep_until(s_next - spin_margin);
        }
        while (clock::now() < s_next) {
            std::this_thread::yield();
        }
        s_next += period;
    } else if (now - s_next > period * 2) {
        s_next = now + period;
    } else {
        s_next += period;
    }
}

void acvd_hook_world_update(ppu_context* ctx)
{
    float dt = static_cast<float>(ctx->fpr[1]);
    if (!(dt > 0.0f) || dt < 1e-4f) dt = 1e-4f;
    if (dt > 0.1f) dt = 0.1f;
    ctx->fpr[1] = static_cast<double>(dt);

    double prev = g_acvd_smooth_dt.load(std::memory_order_relaxed);
    double next = prev * 0.9 + static_cast<double>(dt) * 0.1;
    if (next < 1e-4) next = 1e-4;
    if (next > 0.1)  next = 0.1;
    g_acvd_smooth_dt.store(next, std::memory_order_relaxed);

    static int s_perf = -1;
    if (s_perf < 0) {
        const char* e = std::getenv("VENIDE_PERF");
        s_perf = (e && *e && *e != '0') ? 1 : 0;
    }
    if (s_perf) {
        using clock = std::chrono::steady_clock;
        static auto s_t0 = clock::now();
        static uint64_t s_ticks = 0;
        static double s_dt_sum = 0.0;
        static float s_dt_min = 1e9f, s_dt_max = 0.0f;
        s_ticks++;
        s_dt_sum += dt;
        if (dt < s_dt_min) s_dt_min = dt;
        if (dt > s_dt_max) s_dt_max = dt;
        auto now = clock::now();
        double el = std::chrono::duration<double>(now - s_t0).count();
        if (el >= 5.0) {
            std::fprintf(stderr,
                "[acvd/world] %.1fs: ticks=%llu (%.1f Hz) dt_ms=[min=%.2f avg=%.2f max=%.2f] sim_time=%.2fs\n",
                el, (unsigned long long)s_ticks, s_ticks / el,
                s_dt_min * 1000.0f, (s_dt_sum / (double)s_ticks) * 1000.0, s_dt_max * 1000.0f,
                s_dt_sum);
            s_t0 = now;
            s_ticks = 0;
            s_dt_sum = 0.0;
            s_dt_min = 1e9f;
            s_dt_max = 0.0f;
        }
    }

    func_00A62440(ctx);
}

void acvd_hook_frame_window_01103B00(ppu_context* ctx)
{
    const uint32_t self_ea  = static_cast<uint32_t>(ctx->gpr[3]);
    const uint64_t saved_lr = ctx->lr;
    const uint64_t saved_r2 = ctx->gpr[2];

    /* func_01A70894 is a cross-TOC stub to func_00281F08 (GetApp): compute its
     * TOC directly without touching the caller's stack save slot at r1+0x28. */
    ctx->gpr[2] = saved_r2 + static_cast<int64_t>(static_cast<int32_t>(0xFFFD0000u)) + 0xD0;
    func_00281F08(ctx);
    const uint32_t app_ea = static_cast<uint32_t>(ctx->gpr[3]);
    ctx->lr     = saved_lr;
    ctx->gpr[2] = saved_r2;

    if (!app_ea) {
        ctx->gpr[3] = 1;
        return;
    }

    const int32_t cur_frame   = static_cast<int32_t>(vm_read32(app_ea + 0x4u));
    const int32_t saved_frame = static_cast<int32_t>(vm_read32(self_ea + 0x19Cu));

    int32_t window = 5;
    if (g_acvd_decouple_logic) {
        const double smooth_dt = g_acvd_smooth_dt.load(std::memory_order_relaxed);
        long scaled = std::lround(5.0 / (30.0 * smooth_dt));
        if (scaled < 5)   scaled = 5;
        if (scaled > 500) scaled = 500;
        window = static_cast<int32_t>(scaled);
    }

    ctx->gpr[3] = ((cur_frame - window) > saved_frame) ? 0 : 1;
}

}  // namespace

static void acvd_register_hooks(void)
{
    g_orig_pad_op_update    = find_lifted_fn(kAddrPadOpUpdate);
    g_orig_ac_move_update   = find_lifted_fn(kAddrAcMoveCtrlUpdate);
    g_orig_create_ac_move   = find_lifted_fn(kAddrCreateAcMoveCtrl);
    g_orig_create_ac_cam    = find_lifted_fn(kAddrCreateAcCamAngle);
    g_orig_ac_cam_update    = find_lifted_fn(kAddrAcCamAngleUpdate);
    g_orig_snipe_cam_update = find_lifted_fn(kAddrSnipeCamUpdate);

    const bool have_all_fns =
        g_orig_pad_op_update && g_orig_ac_move_update &&
        g_orig_create_ac_move && g_orig_create_ac_cam &&
        g_orig_ac_cam_update && g_orig_snipe_cam_update;

    const bool vtables_ok =
        verify_vtable_slot(kVtPadOperator,       0x08u, kAddrPadOpUpdate) &&
        verify_vtable_slot(kVtAcMoveController,  0x0Cu, kAddrAcMoveCtrlUpdate) &&
        verify_vtable_slot(kVtAcCameraAngleCtrl, 0x00u, kAddrAcCamAngleUpdate) &&
        verify_vtable_slot(kVtSnipeCameraAngle,  0x00u, kAddrSnipeCamUpdate);

    if (have_all_fns && vtables_ok) {
        ppu_register_function(kAddrPadOpUpdate,      hook_pad_op_update);
        ppu_register_function(kAddrAcMoveCtrlUpdate, hook_ac_move_ctrl_update);
        ppu_register_function(kAddrCreateAcMoveCtrl, hook_create_ac_move);
        ppu_register_function(kAddrCreateAcCamAngle, hook_create_ac_cam);
        ppu_register_function(kAddrAcCamAngleUpdate, hook_ac_cam_angle_update);
        ppu_register_function(kAddrSnipeCamUpdate,   hook_snipe_cam_update);
        std::printf("[acvd] BLUS31194 01.02 hooks registered (native mouse camera: normal pitch/yaw + sniper)\n");
    } else {
        std::printf("[acvd] BLUS31194 hooks registered (native mouse camera skipped: binary is not Update 01.02)\n");
    }

    g_acvd_unlock_fps     = env_wants_unlock_fps();
    g_acvd_decouple_logic = env_wants_decouple_logic();

    if (!verify_acvd_0102_signatures()) {
        std::fprintf(stderr,
            "[acvd] non-01.02 ELF layout detected; skipping 01.02 FPS/decoupling hooks\n");
        return;
    }

    g_acvd_patch_repeat = g_acvd_decouple_logic &&
                          vm_read32(kRepeatDelayEa) == kRepeatDelayOrig &&
                          vm_read32(kRepeatIntervalEa) == kRepeatIntervalOrig;

    ppu_register_function(kAcvdFlipInitAddr,       acvd_hook_flip_init);
    ppu_register_function(kAcvdFlipSetModeAddr,    acvd_hook_flip_set_mode);
    ppu_register_function(kAcvdFlipWaitVBlankAddr, acvd_hook_wait_vblank);
    ppu_register_function(kAcvdWorldUpdateAddr,    acvd_hook_world_update);
    ppu_register_function(kAcvdFrameWindowAddr,    acvd_hook_frame_window_01103B00);

    const char* lim = std::getenv("VENIDE_FPS_LIMIT");
    std::printf("[acvd] BLUS31194 01.02 FPS hooks registered (fps=%s, unlock=%s, decouple=%s, menu_repeat=%s)\n",
                (lim && *lim) ? lim : "native",
                g_acvd_unlock_fps ? "on" : "off",
                g_acvd_decouple_logic ? "on" : "off",
                g_acvd_patch_repeat ? "ok" : "skipped");
}

static void acvd_load_prx_modules(void)
{
    /* ACVD ships a monolithic EBOOT.BIN with no custom game .sprx modules. */
}

static const VenideGameInfo kAcvdGameInfo = {
    "acvd",
    "Armored Core: Verdict Day",
    "BLUS31194",
    "NPWR04749_00",
    acvd_register_hooks,
    acvd_load_prx_modules,
};

extern "C" const VenideGameInfo* venide_game_info(void)
{
    return &kAcvdGameInfo;
}
