/*
 * Armored Core V (BLUS30516) per-game descriptor, hooks, and overrides.
 *
 * Native Mouse Camera Architecture (BLUS30516 Update 01.03):
 *   Mouse deltas are applied directly in radians to ACV's camera and AC yaw
 *   controllers rather than emulating the DualShock 3 right analog stick:
 *
 *   1. Player identification:
 *      - AcPadOperator::{Update, OnPadPitch, OnPadTurn} (0x00A7F398,
 *        0x00A7E77C, 0x00A7EECC) only execute for the local human player and
 *        hold the player's AcInputPacket* at *(this + 0x10).
 *      - AcComponentFactory::{CreateAcMoveController, CreateAcCameraAngleCtrl}
 *        (0x00AE5D7C, 0x00AE6070) pair each spawned AC's AcCameraAngleCtrl*
 *        with its AcMoveController* so AI/enemy ACs are never affected.
 *
 *   2. Normal combat camera:
 *      - AcCameraAngleCtrl::Update (0x00B567A0, vtable 0x01B55108 +0x00):
 *        adds dpitch_rad directly to *(this + 0x38), clamped to
 *        [*(this + 0x64), *(this + 0x60)], clearing pitch velocity (+0x3C)
 *        and auto-return mode (+0x54).
 *      - AcMoveController::Update (0x00A8B6F0, vtable 0x01B4FDC0 +0x0C,
 *        sret in r3, this in r4): adds dyaw_rad / (dt * 60.0f) to the
 *        per-60Hz yaw delta *(this + 0x1CC) before original Update() multiplies
 *        by (dt * 60.0f) and rotates the AC matrix (+0x230) via Mat3::RotateY
 *        (0x009F8610). Bypasses right-stick turn-rate caps cleanly.
 *
 *   3. Sniper / Ready-Position mode:
 *      - SnipeCameraAngleCtrl::Update (0x00C403A8, vtable 0x01B61528 +0x00):
 *        adds dyaw_rad directly to *(this + 0x18) (clamped to [-max_yaw,
 *        +max_yaw] when max_yaw > 0) and dpitch_rad directly to *(this + 0x1C)
 *        (clamped to [min_pitch, max_pitch]), pausing AcMoveController yaw
 *        consumption while sniper mode is active.
 *
 * Arbitrary frame-rate support & framerate-coupled logic decoupling for
 * ACV BLUS30516 Update 01.03 (Dantelion2):
 *
 *  1. DLDefaultFlipController_Ps3Gcm::Initialize (0x0117AF74) &
 *     DLDefaultFlipController_Ps3Gcm::SetFlipMode (0x0117AE68):
 *     ACV caps 3D gameplay to 30 FPS by writing AppDrawDevice+0x96C = 2 (and 1
 *     for 60 FPS menus). Dantelion2's flip controller already implements an
 *     unlocked mode (mode = 5: vblank_interval = 0, cellGcmSetFlipMode(3)
 *     HSYNC_WITH_NOISE), where WaitVBlank (0x011EBE10) returns immediately.
 *     When VENIDE_FPS_LIMIT is set to anything other than "native", these
 *     virtual hooks force mode = 5 so the host pacer (cellGcmSys + Vulkan/D3D12)
 *     controls the frame rate cleanly (30, 60, 90, 120, 144, 240, custom N, or
 *     uncapped).
 *
 *  2. WorldImpl::Update (0x00A54778, virtual):
 *     - Clamps incoming dt (fpr[1]) to [1e-4f, 0.1f] to prevent 1/dt NaN/Inf
 *       on sub-millisecond frames at very high FPS.
 *     - Dynamically updates four exclusive BLUS30516 01.03 constant-pool slots
 *       each frame so coupled math matches original 30 Hz physics at any FPS:
 *         * 0x01BD378C (func_00A8E500 positive over-speed decay 0.01f) ->
 *           1.0f - powf(0.99f, dt * 30.0f)
 *         * 0x01BD3794 (func_00A8E500 negative over-speed decay 0.03f) ->
 *           1.0f - powf(0.97f, dt * 30.0f)
 *         * 0x01BD7020 (func_00B34A40/C60/F00 per-frame decay 0.80f) ->
 *           powf(0.80f, dt * 30.0f)
 *         * 0x01BE59A4 (func_00D713A8 angular lean integrator 1/60.0f) ->
 *           dt * 0.5f  (equals 1/60.0f at 30 Hz; cancels 1/dt scaling)
 *
 *  3. func_00D81750 (virtual):
 *     Scales its 5-frame App->frame_count (+0x4) grace window proportionally
 *     with frame rate so the window remains ~166.7 ms instead of shrinking at
 *     high FPS.
 *
 *  4. AppPad::Update (0x001FBF48) menu key repeat:
 *     Rewrites its delay (0x01D12A18) and interval (0x01D12A1C) frame counts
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

/* BLUS30516 Update 01.03 virtual method addresses (all zero direct bl callers). */
constexpr uint32_t kAddrPadOpPitch       = 0x00A7E77Cu;
constexpr uint32_t kAddrPadOpTurn        = 0x00A7EECCu;
constexpr uint32_t kAddrPadOpUpdate      = 0x00A7F398u;
constexpr uint32_t kAddrAcMoveCtrlUpdate = 0x00A8B6F0u;
constexpr uint32_t kAddrCreateAcMoveCtrl = 0x00AE5D7Cu;
constexpr uint32_t kAddrCreateAcCamAngle = 0x00AE6070u;
constexpr uint32_t kAddrAcCamAngleUpdate = 0x00B567A0u;
constexpr uint32_t kAddrSnipeCamUpdate   = 0x00C403A8u;

/* Known vtable anchors in BLUS30516 1.03 data segment for build verification. */
constexpr uint32_t kVtPadOperator        = 0x01B4FB98u;
constexpr uint32_t kVtAcMoveController   = 0x01B4FDC0u;
constexpr uint32_t kVtAcCameraAngleCtrl  = 0x01B55108u;
constexpr uint32_t kVtSnipeCameraAngle   = 0x01B61528u;

static ppu_fn g_orig_pad_op_pitch       = nullptr;
static ppu_fn g_orig_pad_op_turn        = nullptr;
static ppu_fn g_orig_pad_op_update      = nullptr;
static ppu_fn g_orig_ac_move_update     = nullptr;
static ppu_fn g_orig_create_ac_move     = nullptr;
static ppu_fn g_orig_create_ac_cam      = nullptr;
static ppu_fn g_orig_ac_cam_update      = nullptr;
static ppu_fn g_orig_snipe_cam_update   = nullptr;

/* Player AC tracking state. */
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
    if (opd < 0x01B00000u || opd > 0x02200000u) return false;
    return guest_r32(opd) == expected_fn;
}

static bool is_player_ac_ctrl(uint32_t ac_ctrl_ea)
{
    if (!ac_ctrl_ea) return false;
    const uint32_t player_pkt = g_player_input_packet.load(std::memory_order_acquire);
    if (!player_pkt) return false;
    return guest_r32(ac_ctrl_ea + 0x0Cu) == player_pkt;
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

    /* Pass 1: exact AC spec pointer match (r4 shared across factory calls). */
    const SpawnRecord* best = nullptr;
    uint64_t best_d = UINT64_MAX;
    for (const auto& m : g_move_spawns) {
        if (!m.obj || m.spec != cam->spec) continue;
        uint64_t d = seq_dist(m.seq, cam->seq);
        if (d < best_d) {
            best = &m;
            best_d = d;
        }
    }
    if (best) return best->obj;

    /* Pass 2: fallback to closest spawn from the same AcComponentFactory. */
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
 * Virtual method hooks
 * -------------------------------------------------------------------------*/
static void hook_pad_op_pitch(ppu_context* ctx)
{
    uint32_t pad_op = static_cast<uint32_t>(ctx->gpr[3]);
    if (pad_op) {
        uint32_t pkt = guest_r32(pad_op + 0x10u);
        if (pkt) g_player_input_packet.store(pkt, std::memory_order_release);
    }
    g_orig_pad_op_pitch(ctx);
}

static void hook_pad_op_turn(ppu_context* ctx)
{
    uint32_t pad_op = static_cast<uint32_t>(ctx->gpr[3]);
    if (pad_op) {
        uint32_t pkt = guest_r32(pad_op + 0x10u);
        if (pkt) g_player_input_packet.store(pkt, std::memory_order_release);
    }
    g_orig_pad_op_turn(ctx);
}

static void hook_pad_op_update(ppu_context* ctx)
{
    uint32_t pad_op = static_cast<uint32_t>(ctx->gpr[3]);
    if (pad_op) {
        uint32_t pkt = guest_r32(pad_op + 0x10u);
        if (pkt) g_player_input_packet.store(pkt, std::memory_order_release);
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
    const uint32_t spec    = static_cast<uint32_t>(ctx->gpr[4]);
    g_orig_create_ac_cam(ctx);
    const uint32_t cam_ctrl = static_cast<uint32_t>(ctx->gpr[3]);
    if (cam_ctrl) {
        std::lock_guard<std::mutex> lk(g_spawn_mu);
        g_cam_spawns[g_cam_spawn_idx++ % kSpawnHistorySize] = {
            factory, spec, cam_ctrl, ++g_spawn_seq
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
        float pitch     = guest_rf32(cam_ctrl + 0x38u);
        float max_pitch = guest_rf32(cam_ctrl + 0x60u);
        float min_pitch = guest_rf32(cam_ctrl + 0x64u);
        if (std::isfinite(pitch)) {
            pitch += dpitch_rad;
            if (std::isfinite(min_pitch) && std::isfinite(max_pitch) && min_pitch <= max_pitch) {
                pitch = std::clamp(pitch, min_pitch, max_pitch);
            }
            guest_wf32(cam_ctrl + 0x38u, pitch);
            guest_wf32(cam_ctrl + 0x3Cu, 0.0f); /* clear pitch momentum */
            guest_w32(cam_ctrl + 0x54u, 0u);    /* cancel auto-center return */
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
                 * and applies Mat3::RotateY (func_009F8610) to the AC orientation. */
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

/* Verified ACV BLUS30516 Update 01.03 FPS & logic-decoupling guest addresses */
constexpr uint32_t kAcvFlipCtrlVtable     = 0x01B7CCD0u;
constexpr uint32_t kAcvFlipSetModeOpd     = 0x01CD9128u;
constexpr uint32_t kAcvFlipInitAddr       = 0x0117AF74u;
constexpr uint32_t kAcvFlipSetModeAddr    = 0x0117AE68u;
constexpr uint32_t kAcvFlipWaitVBlankAddr = 0x011EBE10u;
constexpr uint32_t kAcvWorldUpdateAddr    = 0x00A54778u;
constexpr uint32_t kAcvFrameWindowAddr    = 0x00D81750u;

/* Exclusive constant-pool slots (verified single-purpose across all 100 TUs) */
constexpr uint32_t kConstDecayUpEa        = 0x01BD378Cu; /* 0.01f -> 0x3C23D70A (func_00A8E500) */
constexpr uint32_t kConstDecayDnEa        = 0x01BD3794u; /* 0.03f -> 0x3CF5C28F (func_00A8E500) */
constexpr uint32_t kConstDecay08Ea        = 0x01BD7020u; /* 0.80f -> 0x3F4CCCCD (func_00B34A40/C60/F00) */
constexpr uint32_t kConstLeanStepDtEa     = 0x01BE59A4u; /* 1/60f -> 0x3C888889 (func_00D713A8) */

constexpr uint32_t kBitsDecayUpOrig       = 0x3C23D70Au;
constexpr uint32_t kBitsDecayDnOrig       = 0x3CF5C28Fu;
constexpr uint32_t kBitsDecay08Orig       = 0x3F4CCCCDu;
constexpr uint32_t kBitsLeanStepOrig      = 0x3C888889u;

/* AppPad::Update's menu repeat counts, in frames (their only reader) */
constexpr uint32_t kRepeatDelayEa         = 0x01D12A18u;
constexpr uint32_t kRepeatIntervalEa      = 0x01D12A1Cu;
constexpr uint32_t kRepeatDelayOrig       = 15u;
constexpr uint32_t kRepeatIntervalOrig    = 5u;

constexpr uint32_t kDantelionFlipUnlocked = 5u;

bool g_acv_unlock_fps     = false;
bool g_acv_decouple_logic = true;
bool g_acv_patch_consts   = false;
bool g_acv_patch_repeat   = false;

/* VBlanks the game wants each frame held for: 1 in menus, 2 in 3D gameplay. */
std::atomic<uint32_t> g_acv_native_vblanks{1};

std::atomic<double> g_acv_smooth_dt{1.0 / 30.0};

inline uint32_t float_to_bits(float v)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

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

bool verify_acv_0103_signatures()
{
    if (vm_read32(kAcvFlipCtrlVtable + 0x10u) != kAcvFlipSetModeOpd) return false;
    if (vm_read32(kAcvFlipSetModeOpd) != kAcvFlipSetModeAddr) return false;
    return true;
}

bool verify_acv_0103_const_pools()
{
    return vm_read32(kConstDecayUpEa)    == kBitsDecayUpOrig &&
           vm_read32(kConstDecayDnEa)    == kBitsDecayDnOrig &&
           vm_read32(kConstDecay08Ea)    == kBitsDecay08Orig &&
           vm_read32(kConstLeanStepDtEa) == kBitsLeanStepOrig;
}

void acv_hook_flip_set_mode(ppu_context* ctx)
{
    static int s_log_count = 0;
    const uint32_t req = static_cast<uint32_t>(ctx->gpr[4]);
    if (req != kDantelionFlipUnlocked)
        g_acv_native_vblanks.store(req >= 2 && req <= 4 ? req : 1, std::memory_order_relaxed);
    if (g_acv_unlock_fps && req != kDantelionFlipUnlocked) {
        if (s_log_count < 8) {
            std::fprintf(stderr,
                "[acv/fps] DLDefaultFlipController::SetFlipMode(%u -> %u unlocked)\n",
                req, kDantelionFlipUnlocked);
            s_log_count++;
        }
        ctx->gpr[4] = kDantelionFlipUnlocked;
    }
    func_0117AE68(ctx);
}

void acv_hook_flip_init(ppu_context* ctx)
{
    const uint64_t self_ea = ctx->gpr[3];
    func_0117AF74(ctx);
    if (g_acv_unlock_fps && ctx->gpr[3] != 0) {
        const uint64_t saved_ret = ctx->gpr[3];
        const uint64_t saved_lr  = ctx->lr;
        const uint64_t saved_r2  = ctx->gpr[2];
        ctx->gpr[3] = self_ea;
        ctx->gpr[4] = kDantelionFlipUnlocked;
        func_0117AE68(ctx);
        ctx->gpr[3] = saved_ret;
        ctx->lr     = saved_lr;
        ctx->gpr[2] = saved_r2;
        std::fprintf(stderr,
            "[acv/fps] DLDefaultFlipController initialized in unlocked mode (5)\n");
    }
}

void acv_hook_wait_vblank(ppu_context* ctx)
{
    if (!g_acv_unlock_fps) {
        func_011EBE10(ctx);
        return;
    }

    if (g_acv_patch_repeat) {
        static thread_local MenuRepeat s_repeat;
        const uint32_t vblanks = g_acv_native_vblanks.load(std::memory_order_relaxed);
        s_repeat.tick(MenuRepeat::clock::now());
        vm_write32(kRepeatDelayEa,    s_repeat.frames(kRepeatDelayOrig, vblanks));
        vm_write32(kRepeatIntervalEa, s_repeat.frames(kRepeatIntervalOrig, vblanks));
    }

    /* In unlocked mode (mode = 5), WaitVBlank returns immediately and ACV's
     * SPU GCM ring does not stall on cellGcmGetFlipStatus(). Enforce any
     * configured arbitrary FPS cap right here using a steady_clock hybrid
     * sleep+spin deadline so 60/90/120/144/240/custom FPS hit exact cadence,
     * while period == 0 (unlimited) returns immediately. */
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
        /* Re-anchor after stalls/loading screens so we never burst-catch-up. */
        s_next = now + period;
    } else {
        s_next += period;
    }
}

void acv_hook_world_update(ppu_context* ctx)
{
    float dt = static_cast<float>(ctx->fpr[1]);
    if (!(dt > 0.0f) || dt < 1e-4f) dt = 1e-4f;
    if (dt > 0.1f) dt = 0.1f;
    ctx->fpr[1] = static_cast<double>(dt);

    /* Smooth dt for integer frame-window scaling (avoids single-frame spikes). */
    double prev = g_acv_smooth_dt.load(std::memory_order_relaxed);
    double next = prev * 0.9 + static_cast<double>(dt) * 0.1;
    if (next < 1e-4) next = 1e-4;
    if (next > 0.1)  next = 0.1;
    g_acv_smooth_dt.store(next, std::memory_order_relaxed);

    if (g_acv_decouple_logic && g_acv_patch_consts) {
        const float steps30 = dt * 30.0f;
        const float damp_up = 1.0f - std::pow(0.99f, steps30);
        const float damp_dn = 1.0f - std::pow(0.97f, steps30);
        const float damp_08 = std::pow(0.80f, steps30);
        const float lean_dt = dt * 0.5f;
        vm_write32(kConstDecayUpEa,    float_to_bits(damp_up));
        vm_write32(kConstDecayDnEa,    float_to_bits(damp_dn));
        vm_write32(kConstDecay08Ea,    float_to_bits(damp_08));
        vm_write32(kConstLeanStepDtEa, float_to_bits(lean_dt));
    }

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
                "[acv/world] %.1fs: ticks=%llu (%.1f Hz) dt_ms=[min=%.2f avg=%.2f max=%.2f] sim_time=%.2fs\n",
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

    func_00A54778(ctx);
}

void acv_hook_frame_window_00D81750(ppu_context* ctx)
{
    const uint32_t self_ea  = static_cast<uint32_t>(ctx->gpr[3]);
    const uint64_t saved_lr = ctx->lr;
    const uint64_t saved_r2 = ctx->gpr[2];

    func_00227FB0(ctx);
    const uint32_t app_ea = static_cast<uint32_t>(ctx->gpr[3]);
    ctx->lr     = saved_lr;
    ctx->gpr[2] = saved_r2;

    const int32_t cur_frame   = static_cast<int32_t>(vm_read32(app_ea + 0x4u));
    const int32_t saved_frame = static_cast<int32_t>(vm_read32(self_ea + 0x19Cu));

    int32_t window = 5;
    if (g_acv_decouple_logic) {
        const double smooth_dt = g_acv_smooth_dt.load(std::memory_order_relaxed);
        long scaled = std::lround(5.0 / (30.0 * smooth_dt));
        if (scaled < 5)   scaled = 5;
        if (scaled > 500) scaled = 500;
        window = static_cast<int32_t>(scaled);
    }

    ctx->gpr[3] = ((cur_frame - window) > saved_frame) ? 0 : 1;
}

}  // namespace

static void acv_register_hooks(void)
{
    g_orig_pad_op_pitch     = find_lifted_fn(kAddrPadOpPitch);
    g_orig_pad_op_turn      = find_lifted_fn(kAddrPadOpTurn);
    g_orig_pad_op_update    = find_lifted_fn(kAddrPadOpUpdate);
    g_orig_ac_move_update   = find_lifted_fn(kAddrAcMoveCtrlUpdate);
    g_orig_create_ac_move   = find_lifted_fn(kAddrCreateAcMoveCtrl);
    g_orig_create_ac_cam    = find_lifted_fn(kAddrCreateAcCamAngle);
    g_orig_ac_cam_update    = find_lifted_fn(kAddrAcCamAngleUpdate);
    g_orig_snipe_cam_update = find_lifted_fn(kAddrSnipeCamUpdate);

    const bool have_all_fns =
        g_orig_pad_op_pitch && g_orig_pad_op_turn && g_orig_pad_op_update &&
        g_orig_ac_move_update && g_orig_create_ac_move && g_orig_create_ac_cam &&
        g_orig_ac_cam_update && g_orig_snipe_cam_update;

    const bool vtables_ok =
        verify_vtable_slot(kVtPadOperator,       0x48u, kAddrPadOpPitch) &&
        verify_vtable_slot(kVtAcMoveController,  0x0Cu, kAddrAcMoveCtrlUpdate) &&
        verify_vtable_slot(kVtAcCameraAngleCtrl, 0x00u, kAddrAcCamAngleUpdate) &&
        verify_vtable_slot(kVtSnipeCameraAngle,  0x00u, kAddrSnipeCamUpdate);

    if (have_all_fns && vtables_ok) {
        ppu_register_function(kAddrPadOpPitch,       hook_pad_op_pitch);
        ppu_register_function(kAddrPadOpTurn,        hook_pad_op_turn);
        ppu_register_function(kAddrPadOpUpdate,      hook_pad_op_update);
        ppu_register_function(kAddrAcMoveCtrlUpdate, hook_ac_move_ctrl_update);
        ppu_register_function(kAddrCreateAcMoveCtrl, hook_create_ac_move);
        ppu_register_function(kAddrCreateAcCamAngle, hook_create_ac_cam);
        ppu_register_function(kAddrAcCamAngleUpdate, hook_ac_cam_angle_update);
        ppu_register_function(kAddrSnipeCamUpdate,   hook_snipe_cam_update);
        std::printf("[acv] BLUS30516 1.03 hooks registered (native mouse camera: normal pitch/yaw + sniper)\n");
    } else {
        std::printf("[acv] BLUS30516 hooks registered (native mouse camera skipped: binary is not Update 01.03)\n");
    }

    g_acv_unlock_fps     = env_wants_unlock_fps();
    g_acv_decouple_logic = env_wants_decouple_logic();

    if (!verify_acv_0103_signatures()) {
        std::fprintf(stderr,
            "[acv] non-01.03 ELF layout detected; skipping 01.03 FPS/decoupling hooks\n");
        return;
    }

    g_acv_patch_consts = verify_acv_0103_const_pools();
    g_acv_patch_repeat = g_acv_decouple_logic &&
                         vm_read32(kRepeatDelayEa) == kRepeatDelayOrig &&
                         vm_read32(kRepeatIntervalEa) == kRepeatIntervalOrig;

    ppu_register_function(kAcvFlipInitAddr,       acv_hook_flip_init);
    ppu_register_function(kAcvFlipSetModeAddr,    acv_hook_flip_set_mode);
    ppu_register_function(kAcvFlipWaitVBlankAddr, acv_hook_wait_vblank);
    ppu_register_function(kAcvWorldUpdateAddr,    acv_hook_world_update);
    ppu_register_function(kAcvFrameWindowAddr,    acv_hook_frame_window_00D81750);

    const char* lim = std::getenv("VENIDE_FPS_LIMIT");
    std::printf("[acv] BLUS30516 01.03 FPS hooks registered (fps=%s, unlock=%s, decouple=%s, const_patch=%s, menu_repeat=%s)\n",
                (lim && *lim) ? lim : "native",
                g_acv_unlock_fps ? "on" : "off",
                g_acv_decouple_logic ? "on" : "off",
                g_acv_patch_consts ? "ok" : "skipped",
                g_acv_patch_repeat ? "ok" : "skipped");
}

static void acv_load_prx_modules(void)
{
    /* ACV ships a monolithic EBOOT.BIN with no custom game .sprx modules. */
}

static const VenideGameInfo kAcvGameInfo = {
    "acv",
    "Armored Core V",
    "BLUS30516",
    "NPWR03050_00",
    acv_register_hooks,
    acv_load_prx_modules,
};

extern "C" const VenideGameInfo* venide_game_info(void)
{
    return &kAcvGameInfo;
}
