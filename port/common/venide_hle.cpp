/*
 * Shared Venide HLE overrides for Dantelion2 (Armored Core V & Verdict Day).
 *
 * Registered BEFORE ppu_sysprx_register() so context-aware overrides take
 * precedence in ps3recomp's first-match-wins ctx table.
 */
#include "venide_hle.h"
#include "venide_input.h"
#include "venide_movie.h"
#include "vdec_ffmpeg.h"

#define PPU_NO_INLINE_LOADS
#include "ppu_recomp.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

extern "C" {
typedef void (*venide_hle_ctx_fn)(ppu_context*);
typedef unsigned int (*CellGcmGuestAlloc)(unsigned int, unsigned int);
typedef void (*CellGcmGuestWrite32)(unsigned int, unsigned int);

void ps3_hle_register(uint32_t nid, const char* name, void* handler);
void ps3_hle_register_ctx(uint32_t nid, const char* name, venide_hle_ctx_fn fn);
unsigned int cellGcmSetupContext(unsigned int ctx_out_addr,
                                 unsigned int cmdSize,
                                 unsigned int ioSize,
                                 unsigned int ioAddress,
                                 CellGcmGuestAlloc galloc,
                                 CellGcmGuestWrite32 gwrite32);
uint32_t cellGcm_control_guest_addr(void);
void cellGcm_rsx_process_fifo(void);
const char* cellGame_get_title_id(void);
void cellGame_init_from_paramsfo(const char* sfo_path);
int32_t cellSaveDataListLoad2(uint32_t version, void* setList, void* setBuf,
                              void* funcList, void* funcStat, void* funcFile,
                              uint32_t container, void* userdata);
int32_t cellSaveDataAutoLoad2(uint32_t version, const char* dirName, uint32_t errDialog,
                              void* setBuf, void* funcStat, void* funcFile,
                              uint32_t container, void* userdata);
extern int32_t g_cellSaveData_last_stat_cb_result;
int32_t cellPadGetData(uint32_t port_no, void* data);
int cellfs_translate_path(const char* ps3_path, char* host_buf, size_t buf_size);
int32_t cellKbGetData(uint32_t port_no, void* data);
void spu_taskset_signal_task(uint32_t taskset_ea, uint32_t taskId);
int  spu_workload_dispatch_job(const uint8_t* image, uint32_t image_size,
                               uint32_t job_ea, uint32_t job_desc_size);
void spu_lockline_lock(void);
void spu_lockline_unlock(void);
void spu_lockline_lock_ea(uint32_t ea);
void spu_lockline_unlock_ea(uint32_t ea);
int  spu_coh_is_reserved(uint32_t line);
void spu_coh_notify_write(uint32_t line);
void cellSysutilQueueEvent(int slot, uint32_t status, uint32_t param);
void cellSysutil_set_osk_pump(void (*pump)(void));
extern void (*g_spu_line_commit_hook)(uint32_t line);
extern void (*g_rsx_main_release_hook)(uint32_t line);
extern uint64_t (*g_ps3_guest_caller)(uint32_t opd,
                                      uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                                      uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8);
}

static bool venide_path_exists(const char* path)
{
    struct stat st;
    return path && *path && stat(path, &st) == 0;
}

static bool venide_has_patch(char* sfo_out, size_t sfo_cap)
{
    const char* hdd0 = std::getenv("PS3_HDD0_ROOT");
    const char* tid  = cellGame_get_title_id();
    if (!hdd0 || !*hdd0 || !tid || !*tid) return false;
    char sfo[1024];
    std::snprintf(sfo, sizeof(sfo), "%s/game/%s/PARAM.SFO", hdd0, tid);
    if (!venide_path_exists(sfo)) return false;
    if (sfo_out && sfo_cap) {
        std::snprintf(sfo_out, sfo_cap, "%s", sfo);
    }
    return true;
}

enum VenideGameSession {
    VENIDE_SESSION_DISC = 0,
    VENIDE_SESSION_PATCH = 1,
    VENIDE_SESSION_GAMEDATA = 2,
};

static VenideGameSession g_game_session = VENIDE_SESSION_DISC;
static char g_game_session_dir[64] = {};

static constexpr uint32_t kCellGameTypeDisc        = 1u;
static constexpr uint32_t kCellGameAttrPatch       = 1u << 0;
static constexpr int32_t  kCellGameRetNone         = 2;
static constexpr int32_t  kCellGameErrParam        = (int32_t)0x8002CB07u;
static constexpr int32_t  kCellGameErrNotPatch     = (int32_t)0x8002CB27u;
static constexpr uint32_t kCellGameFreeKB          = 20u * 1024u * 1024u; /* 20 GiB */

static void hle_venide_cellGameBootCheck(ppu_context* ctx)
{
    uint32_t type_ea = (uint32_t)ctx->gpr[3];
    uint32_t attr_ea = (uint32_t)ctx->gpr[4];
    uint32_t size_ea = (uint32_t)ctx->gpr[5];
    uint32_t dir_ea  = (uint32_t)ctx->gpr[6];

    const char* tid = cellGame_get_title_id();
    if (!tid || !*tid) tid = "BLUS30516";

    char patch_sfo[1024] = {};
    bool patched = venide_has_patch(patch_sfo, sizeof(patch_sfo));

    if (type_ea) vm_write32(type_ea, kCellGameTypeDisc);
    if (attr_ea) vm_write32(attr_ea, patched ? kCellGameAttrPatch : 0u);
    if (size_ea) {
        vm_write32(size_ea + 0, kCellGameFreeKB);
        vm_write32(size_ea + 4, 0xFFFFFFFFu); /* CELL_GAME_SIZEKB_NOTCALC */
        vm_write32(size_ea + 8, 0u);
    }
    if (dir_ea) {
        size_t len = std::strlen(tid);
        if (len > 31) len = 31;
        std::memcpy(vm_base + dir_ea, tid, len);
        vm_base[dir_ea + len] = '\0';
    }

    g_game_session = VENIDE_SESSION_DISC;
    std::snprintf(g_game_session_dir, sizeof(g_game_session_dir), "%s", tid);

    std::printf("[venide/cellGame] BootCheck: type=%u attr=0x%X titleId='%s'%s\n",
                kCellGameTypeDisc, patched ? kCellGameAttrPatch : 0u, tid,
                patched ? " (PATCH present)" : "");
    ctx->gpr[3] = 0;
}

static void hle_venide_cellGamePatchCheck(ppu_context* ctx)
{
    uint32_t size_ea  = (uint32_t)ctx->gpr[3];
    uint32_t reserved = (uint32_t)ctx->gpr[4];

    if (reserved != 0) {
        ctx->gpr[3] = (uint64_t)(int64_t)kCellGameErrParam;
        return;
    }

    char patch_sfo[1024] = {};
    if (!venide_has_patch(patch_sfo, sizeof(patch_sfo))) {
        std::printf("[venide/cellGame] PatchCheck -> NOTPATCH\n");
        ctx->gpr[3] = (uint64_t)(int64_t)kCellGameErrNotPatch;
        return;
    }

    /* Refresh APP_VER / VERSION from patch PARAM.SFO (keeps CATEGORY=DG). */
    cellGame_init_from_paramsfo(patch_sfo);

    if (size_ea) {
        vm_write32(size_ea + 0, kCellGameFreeKB);
        vm_write32(size_ea + 4, 0xFFFFFFFFu);
        vm_write32(size_ea + 8, 0u);
    }

    const char* tid = cellGame_get_title_id();
    g_game_session = VENIDE_SESSION_PATCH;
    std::snprintf(g_game_session_dir, sizeof(g_game_session_dir), "%s",
                  (tid && *tid) ? tid : "BLUS30516");
    std::printf("[venide/cellGame] PatchCheck -> OK (/dev_hdd0/game/%s)\n",
                g_game_session_dir);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellGameDataCheck(ppu_context* ctx)
{
    uint32_t type    = (uint32_t)ctx->gpr[3];
    uint32_t dir_ea  = (uint32_t)ctx->gpr[4];
    uint32_t size_ea = (uint32_t)ctx->gpr[5];

    const char* dir = dir_ea ? (const char*)(vm_base + dir_ea) : cellGame_get_title_id();
    if (!dir || !*dir) dir = "BLUS30516";

    if (size_ea) {
        vm_write32(size_ea + 0, kCellGameFreeKB);
        vm_write32(size_ea + 4, 0xFFFFFFFFu);
        vm_write32(size_ea + 8, 0u);
    }

    if (type == kCellGameTypeDisc) {
        g_game_session = VENIDE_SESSION_DISC;
        std::snprintf(g_game_session_dir, sizeof(g_game_session_dir), "%s", dir);
        std::printf("[venide/cellGame] DataCheck(type=%u, dir='%s') -> DISC OK\n", type, dir);
        ctx->gpr[3] = 0;
        return;
    }

    g_game_session = VENIDE_SESSION_GAMEDATA;
    std::snprintf(g_game_session_dir, sizeof(g_game_session_dir), "%s", dir);

    bool found = false;
    char probe[1024];
    if (const char* hdd0 = std::getenv("PS3_HDD0_ROOT"); hdd0 && *hdd0) {
        std::snprintf(probe, sizeof(probe), "%s/game/%s", hdd0, dir);
        if (venide_path_exists(probe)) found = true;
    }
    if (!found) {
        if (const char* gd = std::getenv("PS3_GAMEDATA_ROOT"); gd && *gd) {
            std::snprintf(probe, sizeof(probe), "%s/%s", gd, dir);
            if (venide_path_exists(probe)) found = true;
        }
    }

    if (!found && size_ea) {
        vm_write32(size_ea + 4, 0u);
    }

    std::printf("[venide/cellGame] DataCheck(type=%u, dir='%s') -> %s\n",
                type, dir, found ? "OK" : "RET_NONE");
    ctx->gpr[3] = (uint64_t)(int64_t)(found ? 0 : kCellGameRetNone);
}

static void hle_venide_cellGameContentPermit(ppu_context* ctx)
{
    uint32_t cip_ea = (uint32_t)ctx->gpr[3];
    uint32_t usr_ea = (uint32_t)ctx->gpr[4];

    char cip[256];
    char usr[256];
    if (g_game_session == VENIDE_SESSION_DISC) {
        std::snprintf(cip, sizeof(cip), "/dev_bdvd/PS3_GAME");
        std::snprintf(usr, sizeof(usr), "/dev_bdvd/PS3_GAME/USRDIR");
    } else {
        std::snprintf(cip, sizeof(cip), "/dev_hdd0/game/%s", g_game_session_dir);
        std::snprintf(usr, sizeof(usr), "/dev_hdd0/game/%s/USRDIR", g_game_session_dir);
    }

    if (cip_ea) std::memcpy(vm_base + cip_ea, cip, std::strlen(cip) + 1);
    if (usr_ea) std::memcpy(vm_base + usr_ea, usr, std::strlen(usr) + 1);

    std::printf("[venide/cellGame] ContentPermit() -> %s\n", cip);
    ctx->gpr[3] = 0;
}

static unsigned int venide_gcm_alloc(unsigned int size, unsigned int align)
{
    static unsigned int bump = 0x0F700000u;
    if (align < 16) align = 16;
    bump = (bump + align - 1u) & ~(align - 1u);
    unsigned int a = bump;
    bump += (size + 15u) & ~15u;
    return a;
}

static void venide_gcm_write32(unsigned int addr, unsigned int val)
{
    vm_write32(addr, val);
}

/*
 * _cellGcmInitBody (NID 0x15BAE46B):
 *
 * Real PS3 libgcm_sys reserves the first 0x1000 (4 KiB) bytes of ioAddress for
 * the hardware init command buffer and places gCellGcmCurrentContext->begin
 * at ioAddress + 0x1000 (length cmdSize, e.g. 0xFF000 -> total 0x100000).
 *
 * Dantelion2 (ACV & ACVD) relies on this exact layout: after _cellGcmInitBody
 * it pads 0x7000 bytes from begin to reach 0x8000 (32 KiB) and hands
 * ioOffset 0x8000 to DLGfxCommandDispatcher_Ps3Spu. Without the 0x1000 offset,
 * ctx->current sits at ioAddr+0x7000 while the SPU writes put=0x8048, causing
 * the RSX FIFO walker to run 4 KiB ahead of the SPU's commands and miss fences.
 */
static void hle_venide_cellGcmInitBody(ppu_context* ctx)
{
    uint32_t ctx_out = (uint32_t)ctx->gpr[3];
    uint32_t cmdSize = (uint32_t)ctx->gpr[4];
    uint32_t ioSize  = (uint32_t)ctx->gpr[5];
    uint32_t ioAddr  = (uint32_t)ctx->gpr[6];

    std::fprintf(stderr,
        "[venide/gcm] _cellGcmInitBody(ctx_out=0x%08X, cmdSize=0x%X, ioSize=0x%X, ioAddr=0x%08X)\n",
        ctx_out, cmdSize, ioSize, ioAddr);

    cellGcmSetupContext(ctx_out, cmdSize, ioSize, ioAddr,
                        venide_gcm_alloc, venide_gcm_write32);

    if (ioAddr != 0 && ioSize >= cmdSize + 0x1000u) {
        uint32_t cdata = vm_read32(ctx_out);
        if (cdata != 0) {
            uint32_t begin = ioAddr + 0x1000u;
            uint32_t end   = begin + (cmdSize < 0x10000u ? 0x10000u : cmdSize) - 4u;
            /* Place RSX JUMP 0x1000 at IO offset 0 so the FIFO walker lands on 0x1000. */
            vm_write32(ioAddr + 0x0u, 0x20001000u);
            vm_write32(cdata + 0x0u, begin);   /* begin   */
            vm_write32(cdata + 0x4u, end);     /* end     */
            vm_write32(cdata + 0x8u, begin);   /* current */
            uint32_t ctrl = cellGcm_control_guest_addr();
            vm_write32(ctrl + 0x0u, 0x1000u);  /* put = 0x1000 */
            cellGcm_rsx_process_fifo();        /* advance get -> 0x1000 */
            std::fprintf(stderr,
                "[venide/gcm] reserved 4 KiB init FIFO: begin=0x%08X end=0x%08X put/get=0x1000\n",
                begin, end);
        }
    }

    ctx->gpr[3] = 0; /* CELL_OK */
}

/*
 * cellSaveDataListLoad2 (NID 0x1DFBFDD6):
 *
 * When funcList sees dirNum==0 and writes cbResult.result =
 * CELL_SAVEDATA_CBRESULT_OK_LAST (1), real PS3 firmware finishes with CELL_OK.
 * ps3recomp's cellSaveDataListLoad2 omits the OK_LAST early return and falls
 * through to CELL_SAVEDATA_ERROR_NODATA (0x8002B40B), which Dantelion2's error
 * decoder treats as an unhandled fatal error and stalls on a black screen.
 */
static void hle_venide_cellSaveDataListLoad2(ppu_context* ctx)
{
    int32_t rc = cellSaveDataListLoad2(
        (uint32_t)ctx->gpr[3],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[4],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[5],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[6],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[7],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[8],
        (uint32_t)ctx->gpr[9],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[10]);

    constexpr int32_t kCellSaveDataErrNoData = (int32_t)0x8002B40Bu;
    if (rc == kCellSaveDataErrNoData) {
        std::printf("[venide/cellSaveData] ListLoad2 NODATA -> CELL_OK (OK_LAST)\n");
        rc = 0;
    }
    ctx->gpr[3] = (uint64_t)(int64_t)rc;
}

/*
 * cellSaveDataAutoLoad2 (NID 0xFBD5C856):
 *
 * When a save directory does not exist yet (isNewData=1), ACV's funcStat
 * returns CELL_SAVEDATA_CBRESULT_ERR_NODATA (-4). Per Sony PS3 SDK,
 * cellSaveDataAutoLoad2 must return CELL_SAVEDATA_ERROR_CBRESULT (0x8002B401)
 * so Dantelion2's decoder (func_01534990) inspects its saved callback error
 * and initializes default Options (Music/Effects/Voice Volume = 10).
 * ps3recomp's cellSaveDataAutoLoad2 maps NODATA to CELL_OK (0) for flOw,
 * which tricked ACV into parsing an uninitialized buffer as a loaded save
 * (Music=0, Effects=0, Voice=0, Vibration=183), muting the entire game.
 */
static void hle_venide_cellSaveDataAutoLoad2(ppu_context* ctx)
{
    uint32_t dir_ea = (uint32_t)ctx->gpr[4];
    const char* dir_name = dir_ea ? (const char*)(vm_base + dir_ea) : "";

    bool has_save = false;
    if (dir_name[0]) {
        const char* root = std::getenv("PS3_GAMEDATA_ROOT");
        char probe[1280];
        if (root && *root) {
            std::snprintf(probe, sizeof probe,
                          "%s/dev_hdd0/home/00000001/savedata/%s/PARAM.SFO",
                          root, dir_name);
        } else {
            std::snprintf(probe, sizeof probe,
                          "./gamedata/dev_hdd0/home/00000001/savedata/%s/PARAM.SFO",
                          dir_name);
        }
        has_save = venide_path_exists(probe);
    }

    g_cellSaveData_last_stat_cb_result = 0;
    int32_t rc = cellSaveDataAutoLoad2(
        (uint32_t)ctx->gpr[3],
        (const char*)(uintptr_t)dir_ea,
        (uint32_t)ctx->gpr[5],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[6],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[7],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[8],
        (uint32_t)ctx->gpr[9],
        (void*)(uintptr_t)(uint32_t)ctx->gpr[10]);

    constexpr int32_t kCellSaveDataErrCbResult = (int32_t)0x8002B401u;
    if (!has_save && rc == 0 && g_cellSaveData_last_stat_cb_result < 0) {
        std::printf("[venide/cellSaveData] AutoLoad2('%s') cbResult=%d -> ERROR_CBRESULT (0x8002B401)\n",
                    dir_name, g_cellSaveData_last_stat_cb_result);
        rc = kCellSaveDataErrCbResult;
    }
    ctx->gpr[3] = (uint64_t)(int64_t)rc;
}

/*
 * _cellSpursLFQueueInitialize (NID 0x011EE38B) &
 * _cellSpursLFQueuePushBody   (NID 0x8A85674D):
 *
 * Real PS3 SDK CellSyncLFQueue / CellSpursLFQueue 128-byte BE layout (verified
 * directly against Dantelion2's SPU DCX decompressor image=1):
 *   +0x00 u16 pop1.m_h1 (ack mask)     +0x08 u16 push1.m_h5
 *   +0x02 u16 pop1.m_h2                +0x0A u16 push1.m_h6
 *   +0x04 u16 pop1.m_h3 (m_pop)        +0x0C u16 push1.m_h7 (m_push copy)
 *   +0x06 u16 pop1.m_h4 (m_push)       +0x0E u16 push1.m_h8 (m_pop2)
 *   +0x10 u32 m_size                   +0x14 u32 m_depth
 *   +0x18 u64 m_buffer                 +0x24 u32 m_direction (0..3)
 *   +0x30 u16 pop_wait_pack ((head<<10)|(head2<<5)|tail, mod 30)
 *   +0x32 u16[15] pop_wait_ids         +0x70 u64 m_eaSignal (taskset)
 *
 * ps3recomp's _cellSpursLFQueueInitialize wrote depth to +0x0C and left +0x24
 * zero, and lacked _cellSpursLFQueuePushBody completely, leaving SPU DCX
 * workers permanently asleep in WAIT_SIGNAL.
 */
static std::mutex g_lfq_mu;

static inline uint16_t venide_raw_r16(uint32_t a)
{
    const uint8_t* p = vm_base + a;
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static inline void venide_raw_w16(uint32_t a, uint16_t v)
{
    uint8_t* p = vm_base + a;
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void venide_raw_w32(uint32_t a, uint32_t v)
{
    uint8_t* p = vm_base + a;
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static inline void venide_raw_w64(uint32_t a, uint64_t v)
{
    venide_raw_w32(a, (uint32_t)(v >> 32));
    venide_raw_w32(a + 4u, (uint32_t)v);
}

static void hle_venide_cellSpursLFQueueInitialize(ppu_context* ctx)
{
    uint32_t owner_ea  = (uint32_t)ctx->gpr[3];
    uint32_t queue_ea  = (uint32_t)ctx->gpr[4];
    uint32_t buffer_ea = (uint32_t)ctx->gpr[5];
    uint32_t size      = (uint32_t)ctx->gpr[6];
    uint32_t depth     = (uint32_t)ctx->gpr[7];
    uint32_t direction = (uint32_t)ctx->gpr[8];

    if (!queue_ea || !buffer_ea) {
        ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410901u;
        return;
    }
    if (!size || !depth) {
        ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u;
        return;
    }

    std::lock_guard<std::mutex> lk(g_lfq_mu);
    spu_lockline_lock();
    std::memset(vm_base + queue_ea, 0, 128);
    venide_raw_w32(queue_ea + 0x10u, size);
    venide_raw_w32(queue_ea + 0x14u, depth);
    venide_raw_w64(queue_ea + 0x18u, (uint64_t)buffer_ea);
    venide_raw_w32(queue_ea + 0x24u, direction);
    venide_raw_w64(queue_ea + 0x70u, (uint64_t)owner_ea);
    if (spu_coh_is_reserved(queue_ea & ~127u)) spu_coh_notify_write(queue_ea & ~127u);
    spu_lockline_unlock();
    std::memset(vm_base + buffer_ea, 0, (size_t)size * (size_t)depth);

    std::printf("[venide/spurs] _LFQueueInitialize(owner=0x%08X q=0x%08X buf=0x%08X size=%u depth=%u dir=%u)\n",
                owner_ea, queue_ea, buffer_ea, size, depth, direction);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursLFQueuePushBody(ppu_context* ctx)
{
    uint32_t q          = (uint32_t)ctx->gpr[3];
    uint32_t data_ea    = (uint32_t)ctx->gpr[4];
    uint32_t isBlocking = (uint32_t)ctx->gpr[5];

    if (!q || !data_ea) {
        ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410901u;
        return;
    }

    uint32_t size    = vm_read32(q + 0x10u);
    uint32_t depth   = vm_read32(q + 0x14u);
    uint32_t buf_ea  = (uint32_t)vm_read64(q + 0x18u);
    uint32_t taskset = (uint32_t)vm_read64(q + 0x70u);
    if (!size || !depth || !buf_ea) {
        ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u;
        return;
    }

    uint32_t mod2 = depth * 2u;
    int woke_task = -1;
    uint16_t slot = 0;

    for (;;) {
        std::unique_lock<std::mutex> lk(g_lfq_mu);
        spu_lockline_lock();
        uint16_t m_pop2 = venide_raw_r16(q + 0x00u);
        uint16_t m_push = venide_raw_r16(q + 0x08u);
        uint32_t used = (m_push >= m_pop2) ? (uint32_t)(m_push - m_pop2)
                                           : (uint32_t)(m_push + mod2 - m_pop2);
        if (used >= depth) {
            spu_lockline_unlock();
            lk.unlock();
            if (!isBlocking) {
                ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x8041010Au; /* CELL_SYNC_ERROR_BUSY */
                return;
            }
            usleep(100);
            continue;
        }

        slot = (uint16_t)(m_push % depth);
        std::memcpy(vm_base + buf_ea + (size_t)slot * size, vm_base + data_ea, size);
        __sync_synchronize();

        uint16_t next_push = (uint16_t)((m_push + 1u) % mod2);
        venide_raw_w16(q + 0x08u, next_push);
        venide_raw_w16(q + 0x0Eu, next_push);

        /* Pop one waiting SPU task from the +0x30 waiter ring if any. */
        uint16_t pack  = venide_raw_r16(q + 0x30u);
        uint16_t tail  = (uint16_t)(pack & 31u);
        uint16_t head2 = (uint16_t)((pack >> 5) & 31u);
        uint16_t head  = (uint16_t)((pack >> 10) & 31u);
        if (head != tail) {
            uint32_t off = (head <= 14u) ? (0x32u + head * 2u)
                                         : (0x32u + (head - 15u) * 2u);
            uint16_t tid_val = venide_raw_r16(q + off);
            uint16_t next_head = (uint16_t)((head + 1u) % 30u);
            uint16_t new_pack = (uint16_t)((next_head << 10) | (head2 << 5) | tail);
            venide_raw_w16(q + 0x30u, new_pack);
            woke_task = (int)tid_val;
        }
        /* Invalidate any SPU GETLLAR reservation on this 128-byte lockline so
         * an in-flight SPU PUTLLC retries instead of overwriting m_push/pack. */
        if (spu_coh_is_reserved(q & ~127u)) spu_coh_notify_write(q & ~127u);
        __sync_synchronize();
        spu_lockline_unlock();
        break;
    }

    if (woke_task >= 0 && taskset) {
        spu_taskset_signal_task(taskset, (uint32_t)(woke_task & 0x7Fu));
    }

    static int s_push_log = 0;
    if (s_push_log < 12) {
        std::fprintf(stderr, "[venide/spurs] _LFQueuePush#%d(q=0x%08X slot=%u woke=%d taskset=0x%08X)\n",
                     s_push_log, q, (unsigned)slot, woke_task, taskset);
        s_push_log++;
    }
    ctx->gpr[3] = 0;
}

/*
 * cellSail lifecycle + Future + ReplaceEventHandler overrides:
 *
 * Dantelion2 (ACV/ACVD) initializes CellSailPlayer with a bootstrap callback
 * that calls cellSailFutureSet + cellSailPlayerReplaceEventHandler on BOOT
 * completion to switch to the main event queue handler, then calls
 * cellSailFutureGet, OpenStream, OpenEsVideo/Audio, Start, and SetRepeatMode.
 * ps3recomp's cellSail.c lacks ReplaceEventHandler, Future*, OpenEs*, and
 * SetParameter, leaving the player stuck before OpenStream/Start reach the
 * title's event queue.
 */
struct VenideSailPlayer {
    bool     in_use;
    uint32_t self_ea;
    uint32_t callback_ea;
    uint32_t arg_ea;
    int32_t  repeat_mode;
    int32_t  state;
    uint32_t desc_handle;
    /* The pictures the title takes with GraphicsAdapterGetFrame. */
    uint32_t     adapter_ea;
    VenideMovie* movie;
    VenideMoviePicture picture;
    uint64_t     due;              /* when `picture` is shown, 90 kHz since the start */
    bool         taken;            /* the title has it */
    uint32_t     session;          /* the title asks for the format when it changes */
    uint32_t     buffers[4];       /* its own memory, from the adapter's pAlloc */
    uint32_t     buffer_count;
    uint32_t     shown;            /* pictures handed over since Start */
    std::chrono::steady_clock::time_point start;
    bool         paused;
    std::chrono::steady_clock::time_point paused_at;
};

struct VenideSailDesc {
    bool     in_use;
    int32_t  stream_type;
    uint32_t player_ea;
    char     uri[512];
};

static constexpr int kVenideSailMaxPlayers = 8;
static constexpr int kVenideSailMaxDescs   = 16;
static VenideSailPlayer g_sail_players[kVenideSailMaxPlayers] = {};
static VenideSailDesc   g_sail_descs[kVenideSailMaxDescs]     = {};
static std::mutex       g_sail_movie_mtx;   /* the movie fields: GetFrame has its own thread */
static uint32_t         g_sail_session = 0;

/* cellSailGraphicsAdapterInitialize's callbacks: the title owns the picture memory. */
struct VenideSailAdapter { uint32_t self_ea, alloc_opd, free_opd, arg_ea; };
static VenideSailAdapter g_sail_adapters[kVenideSailMaxPlayers] = {};
static constexpr uint32_t kSailAdapterFrames = 0x40u;  /* room in its 256 opaque bytes for u32[4] */

static constexpr uint32_t kSailEvCallCompleted     = 2u;
static constexpr uint32_t kSailEvStateChanged      = 3u;
static constexpr uint32_t kSailEvStreamOpened      = 4u;
static constexpr uint32_t kSailEvStreamClosed      = 5u;
static constexpr uint32_t kSailEvEsOpened          = 9u;
enum {
    kSailCallBoot         = 1u,
    kSailCallOpenStream   = 2u,
    kSailCallCloseStream  = 3u,
    kSailCallOpenEsAudio  = 4u,
    kSailCallOpenEsVideo  = 5u,
    kSailCallOpenEsUser   = 6u,
    kSailCallCloseEsAudio = 7u,
    kSailCallCloseEsVideo = 8u,
    kSailCallCloseEsUser  = 9u,
    kSailCallStart        = 10u,
    kSailCallStop         = 11u,
};
enum {
    kSailStBootTrans  = 1u,
    kSailStClosed     = 2u,
    kSailStOpenTrans  = 3u,
    kSailStOpened     = 4u,
    kSailStStartTrans = 5u,
    kSailStRunning    = 6u,
    kSailStStopTrans  = 7u,
    kSailStCloseTrans = 8u,
};

static int venide_sail_find(uint32_t self_ea)
{
    for (int i = 0; i < kVenideSailMaxPlayers; i++) {
        if (g_sail_players[i].in_use && g_sail_players[i].self_ea == self_ea)
            return i;
    }
    return -1;
}

static void venide_sail_notify(int slot, uint32_t major, uint32_t minor,
                               uint64_t arg0, uint64_t arg1)
{
    if (slot < 0 || !g_ps3_guest_caller) return;
    uint32_t cb  = g_sail_players[slot].callback_ea;
    uint32_t arg = g_sail_players[slot].arg_ea;
    if (!cb) return;
    g_ps3_guest_caller(cb, (uint64_t)arg, ((uint64_t)major << 32) | minor,
                       arg0, arg1, 0, 0, 0, 0);
}

static void venide_sail_call(int slot, uint32_t call, uint32_t via,
                             uint32_t to, uint64_t userParam)
{
    venide_sail_notify(slot, kSailEvStateChanged, 0, via, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, call, 0, userParam);
    g_sail_players[slot].state = (int32_t)to;
    venide_sail_notify(slot, kSailEvStateChanged, 0, to, 0);
}

static VenideSailAdapter* venide_sail_adapter(uint32_t self_ea)
{
    for (VenideSailAdapter& a : g_sail_adapters)
        if (a.self_ea == self_ea) return &a;
    return nullptr;
}

static void venide_sail_close_movie(int slot)
{
    VenideSailPlayer& p = g_sail_players[slot];
    uint32_t count = 0;
    {
        std::lock_guard<std::mutex> lk(g_sail_movie_mtx);
        venide_movie_close(p.movie);
        p.movie = nullptr;
        std::swap(count, p.buffer_count);
    }
    VenideSailAdapter* a = venide_sail_adapter(p.adapter_ea);
    if (!count || !a) return;
    for (uint32_t i = 0; i < count; i++) vm_write32(a->self_ea + kSailAdapterFrames + i * 4u, p.buffers[i]);
    if (g_ps3_guest_caller) g_ps3_guest_caller(a->free_opd, a->arg_ea, count, a->self_ea + kSailAdapterFrames, 0, 0, 0, 0, 0);
}

/* Without a decoder the title gets no picture and drops the movie by itself. */
static void venide_sail_open_movie(int slot)
{
    VenideSailPlayer& p = g_sail_players[slot];
    const uint32_t desc = p.desc_handle - 0x100u;
    VenideSailAdapter* a = p.adapter_ea ? venide_sail_adapter(p.adapter_ea) : nullptr;
    if (desc >= (uint32_t)kVenideSailMaxDescs || !a) return;
    const char* uri = g_sail_descs[desc].uri;
    if (!std::strncmp(uri, "x-cell-fs://", 12)) uri += 12;
    char path[1024];
    if (cellfs_translate_path(uri, path, sizeof path) != 0) return;
    VenideMovie* movie = venide_movie_open(path);
    VenideMoviePicture picture{};
    if (!movie || !venide_movie_next(movie, &picture)) {
        std::printf("[venide/sail] no pictures from %s\n", uri);
        venide_movie_close(movie);
        return;
    }
    const uint32_t frames = a->self_ea + kSailAdapterFrames;
    for (uint32_t i = 0; i < 4u; i++) vm_write32(frames + i * 4u, 0);
    if (g_ps3_guest_caller) g_ps3_guest_caller(a->alloc_opd, a->arg_ea, picture.width * picture.height * 4u, 4, frames, 0, 0, 0, 0);
    std::lock_guard<std::mutex> lk(g_sail_movie_mtx);
    p.buffer_count = 0;
    for (uint32_t i = 0; i < 4u; i++)
        if (uint32_t ea = vm_read32(frames + i * 4u)) p.buffers[p.buffer_count++] = ea;
    p.movie   = movie;
    p.picture = picture;
    p.session = ++g_sail_session;
    p.shown   = 0;
    p.due     = 0;
    p.taken   = false;
    p.paused  = false;
    p.start   = std::chrono::steady_clock::now();
}

static void hle_venide_cellSailPlayerInitialize2(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint32_t cb_ea   = (uint32_t)ctx->gpr[5];
    uint32_t arg_ea  = (uint32_t)ctx->gpr[6];
    if (!self_ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::memset(vm_base + self_ea, 0, 0x200);
    int slot = venide_sail_find(self_ea);
    if (slot < 0) {
        for (int i = 0; i < kVenideSailMaxPlayers; i++) {
            if (!g_sail_players[i].in_use) { slot = i; break; }
        }
    }
    if (slot >= 0) {
        venide_sail_close_movie(slot);
        g_sail_players[slot] = {};
        g_sail_players[slot].in_use      = true;
        g_sail_players[slot].self_ea     = self_ea;
        g_sail_players[slot].callback_ea = cb_ea;
        g_sail_players[slot].arg_ea      = arg_ea;
    }
    std::printf("[venide/sail] PlayerInitialize2(self=0x%08X cb=0x%08X arg=0x%08X)\n",
                self_ea, cb_ea, arg_ea);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerCreateDescriptor(ppu_context* ctx)
{
    uint32_t player_ea   = (uint32_t)ctx->gpr[3];
    int32_t  stream_type = (int32_t)ctx->gpr[4];
    uint32_t uri_ea      = (uint32_t)ctx->gpr[6];
    uint32_t desc_out_ea = (uint32_t)ctx->gpr[7];

    char uri[512] = {};
    if (uri_ea) {
        for (size_t i = 0; i < sizeof(uri) - 1; i++) {
            char c = (char)vm_read8(uri_ea + (uint32_t)i);
            uri[i] = c;
            if (!c) break;
        }
    }
    if (!desc_out_ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    for (int i = 0; i < kVenideSailMaxDescs; i++) {
        if (!g_sail_descs[i].in_use) {
            g_sail_descs[i].in_use      = true;
            g_sail_descs[i].stream_type = stream_type;
            g_sail_descs[i].player_ea   = player_ea;
            std::snprintf(g_sail_descs[i].uri, sizeof(g_sail_descs[i].uri), "%s", uri);
            uint32_t handle = (uint32_t)(0x100 + i);
            vm_write32(desc_out_ea, handle);
            std::printf("[venide/sail] CreateDescriptor(player=0x%08X type=%d uri=\"%s\") -> 0x%X\n",
                        player_ea, stream_type, uri, handle);
            ctx->gpr[3] = 0;
            return;
        }
    }
    ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610702u;
}

static void hle_venide_cellSailPlayerDestroyDescriptor(ppu_context* ctx)
{
    uint32_t h = (uint32_t)ctx->gpr[4];
    if (h >= 0x100u && h < 0x100u + (uint32_t)kVenideSailMaxDescs) {
        g_sail_descs[h - 0x100u].in_use = false;
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerAddDescriptor(ppu_context* ctx)
{
    uint32_t player_ea = (uint32_t)ctx->gpr[3];
    uint32_t h         = (uint32_t)ctx->gpr[4];
    int slot = venide_sail_find(player_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    g_sail_players[slot].desc_handle = h;
    std::printf("[venide/sail] AddDescriptor(player=0x%08X desc=0x%X)\n", player_ea, h);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailDescriptorGetStreamType(ppu_context* ctx)
{
    uint32_t h = (uint32_t)ctx->gpr[3];
    if (h >= 0x100u && h < 0x100u + (uint32_t)kVenideSailMaxDescs &&
        g_sail_descs[h - 0x100u].in_use) {
        /* Real PS3 SDK ABI: cellSailDescriptorGetStreamType(pDesc) returns streamType in r3. */
        ctx->gpr[3] = (uint64_t)(int64_t)g_sail_descs[h - 0x100u].stream_type;
        return;
    }
    ctx->gpr[3] = 0; /* CELL_SAIL_STREAM_PAMF */
}

static void hle_venide_cellSailPlayerFinalize(ppu_context* ctx)
{
    int slot = venide_sail_find((uint32_t)ctx->gpr[3]);
    if (slot >= 0) {
        venide_sail_close_movie(slot);
        g_sail_players[slot].in_use = false;
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerReplaceEventHandler(ppu_context* ctx)
{
    uint32_t self_ea    = (uint32_t)ctx->gpr[3];
    uint32_t new_cb     = (uint32_t)ctx->gpr[4];
    uint32_t new_arg    = (uint32_t)ctx->gpr[5];
    uint32_t old_cb_ea  = (uint32_t)ctx->gpr[6];
    uint32_t old_arg_ea = (uint32_t)ctx->gpr[7];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    if (old_cb_ea)  vm_write32(old_cb_ea,  g_sail_players[slot].callback_ea);
    if (old_arg_ea) vm_write32(old_arg_ea, g_sail_players[slot].arg_ea);
    g_sail_players[slot].callback_ea = new_cb;
    g_sail_players[slot].arg_ea      = new_arg;
    std::printf("[venide/sail] ReplaceEventHandler(self=0x%08X cb=0x%08X arg=0x%08X)\n",
                self_ea, new_cb, new_arg);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerBoot(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint64_t uparam  = ctx->gpr[4];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerBoot(self=0x%08X param=0x%llX)\n",
                self_ea, (unsigned long long)uparam);
    venide_sail_call(slot, kSailCallBoot, kSailStBootTrans, kSailStClosed, uparam);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerOpenStream(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint64_t uparam  = ctx->gpr[4];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerOpenStream(self=0x%08X desc=0x%X param=0x%llX)\n",
                self_ea, g_sail_players[slot].desc_handle, (unsigned long long)uparam);
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStOpenTrans, 0);
    venide_sail_notify(slot, kSailEvStreamOpened, 0, g_sail_players[slot].desc_handle, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, kSailCallOpenStream, 0, uparam);
    g_sail_players[slot].state = (int32_t)kSailStOpened;
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStOpened, 0);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerCloseStream(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint64_t uparam  = ctx->gpr[4];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    venide_sail_close_movie(slot);
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStCloseTrans, 0);
    venide_sail_notify(slot, kSailEvStreamClosed, 0, g_sail_players[slot].desc_handle, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, kSailCallCloseStream, 0, uparam);
    g_sail_players[slot].state = (int32_t)kSailStClosed;
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStClosed, 0);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerOpenEsVideo(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerOpenEsVideo(self=0x%08X idx=%u)\n",
                self_ea, (unsigned)ctx->gpr[4]);
    venide_sail_notify(slot, kSailEvEsOpened, 0, 1u /* VIDEO */, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, kSailCallOpenEsVideo, 0, ctx->gpr[7]);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerOpenEsAudio(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerOpenEsAudio(self=0x%08X idx=%u)\n",
                self_ea, (unsigned)ctx->gpr[4]);
    venide_sail_notify(slot, kSailEvEsOpened, 0, 0u /* AUDIO */, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, kSailCallOpenEsAudio, 0, ctx->gpr[7]);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerStart(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint64_t uparam  = ctx->gpr[5];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerStart(self=0x%08X)\n", self_ea);
    venide_sail_close_movie(slot);
    venide_sail_open_movie(slot);
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStStartTrans, 0);
    venide_sail_notify(slot, kSailEvCallCompleted, kSailCallStart, 0, uparam);
    g_sail_players[slot].state = (int32_t)kSailStRunning;
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStRunning, 0);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerStop(ppu_context* ctx)
{
    uint32_t self_ea = (uint32_t)ctx->gpr[3];
    uint64_t uparam  = ctx->gpr[4];
    int slot = venide_sail_find(self_ea);
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::printf("[venide/sail] PlayerStop(self=0x%08X)\n", self_ea);
    venide_sail_call(slot, kSailCallStop, kSailStStopTrans, kSailStOpened, uparam);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerSetRepeatMode(ppu_context* ctx)
{
    int slot = venide_sail_find((uint32_t)ctx->gpr[3]);
    int32_t mode = (int32_t)ctx->gpr[4];
    if (slot < 0) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    g_sail_players[slot].repeat_mode = mode;
    ctx->gpr[3] = (uint64_t)(int64_t)mode;
}

static void hle_venide_cellSailOk(ppu_context* ctx)
{
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailFutureInitialize(ppu_context* ctx)
{
    uint32_t ea = (uint32_t)ctx->gpr[3];
    if (ea) std::memset(vm_base + ea, 0, 16);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailFutureSet(ppu_context* ctx)
{
    uint32_t ea = (uint32_t)ctx->gpr[3];
    int32_t  rc = (int32_t)ctx->gpr[4];
    if (ea) {
        vm_write32(ea + 0u, 1u); /* done */
        vm_write32(ea + 4u, (uint32_t)rc);
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailFutureGet(ppu_context* ctx)
{
    uint32_t ea     = (uint32_t)ctx->gpr[3];
    uint32_t out_ea = (uint32_t)ctx->gpr[5];
    int32_t  rc     = ea ? (int32_t)vm_read32(ea + 4u) : 0;
    if (out_ea) vm_write32(out_ea, (uint32_t)rc);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerSetGraphicsAdapter(ppu_context* ctx)
{
    int slot = venide_sail_find((uint32_t)ctx->gpr[3]);
    if (slot >= 0) g_sail_players[slot].adapter_ea = (uint32_t)ctx->gpr[5];
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailPlayerSetPaused(ppu_context* ctx)
{
    int slot = venide_sail_find((uint32_t)ctx->gpr[3]);
    const bool paused = (ctx->gpr[4] & 0xFFu) != 0;
    if (slot >= 0) {
        std::lock_guard<std::mutex> lk(g_sail_movie_mtx);
        VenideSailPlayer& p = g_sail_players[slot];
        const auto now = std::chrono::steady_clock::now();
        if (paused && !p.paused) p.paused_at = now;
        if (!paused && p.paused) p.start += now - p.paused_at;
        p.paused = paused;
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailGraphicsAdapterInitialize(ppu_context* ctx)
{
    const uint32_t self_ea = (uint32_t)ctx->gpr[3];
    const uint32_t funcs   = (uint32_t)ctx->gpr[4];
    if (!self_ea || !funcs) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80610701u; return; }
    std::memset(vm_base + self_ea, 0, 0x100);
    VenideSailAdapter* a = venide_sail_adapter(self_ea);
    if (!a) a = venide_sail_adapter(0);
    /* CellSailGraphicsAdapterFuncs: pMakeup, pCleanup, pFormatChanged, pAlloc, pFree */
    if (a) *a = { self_ea, vm_read32(funcs + 12u), vm_read32(funcs + 16u), (uint32_t)ctx->gpr[5] };
    ctx->gpr[3] = 0;
}

static int venide_sail_find_adapter(uint32_t adapter_ea)
{
    for (int i = 0; i < kVenideSailMaxPlayers; i++)
        if (g_sail_players[i].in_use && g_sail_players[i].adapter_ea == adapter_ea) return i;
    return -1;
}

static void hle_venide_cellSailGraphicsAdapterFinalize(ppu_context* ctx)
{
    const uint32_t self_ea = (uint32_t)ctx->gpr[3];
    int slot = venide_sail_find_adapter(self_ea);
    if (slot >= 0) {
        venide_sail_close_movie(slot);
        g_sail_players[slot].adapter_ea = 0;
    }
    if (VenideSailAdapter* a = self_ea ? venide_sail_adapter(self_ea) : nullptr) *a = {};
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSailSoundAdapterGetFrame(ppu_context* ctx)
{
    /* CELL_SAIL_SYNC_UNDERFLOW (1): no decoded audio ready. */
    ctx->gpr[3] = 1;
}

/* cellSailGraphicsAdapterGetFrame(adapter, CellSailGraphicsFrameInfo* { u32 pBuffer,
 * sessionId, tag; s32 status; u64 pts }): the newest picture that is due, if the title
 * has not had it, else UNDERFLOW (1) and it keeps the one it has. */
static void hle_venide_cellSailGraphicsAdapterGetFrame(ppu_context* ctx)
{
    const uint32_t info = (uint32_t)ctx->gpr[4];
    const int slot = venide_sail_find_adapter((uint32_t)ctx->gpr[3]);
    ctx->gpr[3] = 1;
    if (slot < 0 || !info) return;
    VenideSailPlayer& p = g_sail_players[slot];
    bool ended = false;
    {
        std::lock_guard<std::mutex> lk(g_sail_movie_mtx);
        if (!p.movie || !p.buffer_count || p.paused || p.state != (int32_t)kSailStRunning) return;
        using ticks90k = std::chrono::duration<uint64_t, std::ratio<1, 90000>>;
        const auto now = std::chrono::steady_clock::now();
        uint64_t t = std::chrono::duration_cast<ticks90k>(now - p.start).count();
        /* After a stall carry on from here: decoding what was missed would stall again. */
        const uint64_t next_due = p.due + p.picture.ticks;
        if (t > next_due + 90000u / 4u) {
            p.start += std::chrono::duration_cast<std::chrono::steady_clock::duration>(ticks90k(t - next_due));
            t = next_due;
        }
        while (t >= p.due + p.picture.ticks) {
            VenideMoviePicture picture;
            if (!venide_movie_next(p.movie, &picture)) {
                if (p.repeat_mode) {
                    venide_movie_rewind(p.movie);
                    ended = !venide_movie_next(p.movie, &picture);
                } else {
                    ended = true;
                }
            }
            if (ended) break;
            p.due    += p.picture.ticks;
            p.picture = picture;
            p.taken   = false;
        }
        if (!ended) {
            if (p.taken) return;
            const uint32_t buffer = p.buffers[p.shown % p.buffer_count];
            vdec_store_picture(buffer, p.picture.yuv, p.picture.width, p.picture.height,
                               1 /* RGBA32 */, 1 /* BT.709 */, 255);
            vm_write32(info + 0u, buffer);
            vm_write32(info + 4u, p.session);
            vm_write32(info + 8u, ++p.shown);
            vm_write32(info + 12u, 0);
            vm_write64(info + 16u, p.due);
            p.taken = true;
            ctx->gpr[3] = 0;
            return;
        }
        p.state = (int32_t)kSailStOpened;
    }
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStStopTrans, 0);
    venide_sail_notify(slot, kSailEvStateChanged, 0, kSailStOpened, 0);
}

static void hle_venide_cellSailGraphicsAdapterGetFormat(ppu_context* ctx)
{
    uint32_t fmt_ea = (uint32_t)ctx->gpr[4];
    if (fmt_ea) {
        /* CellSailVideoFormat: coding=0, scan=0, bitsPerColor=8, frameRate=0,
         * width, height, pitch, alpha=0 */
        std::memset(vm_base + fmt_ea, 0, 32);
        uint32_t w = 1280u, h = 720u;
        const int slot = venide_sail_find_adapter((uint32_t)ctx->gpr[3]);
        if (slot >= 0) {
            std::lock_guard<std::mutex> lk(g_sail_movie_mtx);
            if (g_sail_players[slot].movie) {
                w = g_sail_players[slot].picture.width;
                h = g_sail_players[slot].picture.height;
            }
        }
        vm_write8(fmt_ea + 0u, 2u); /* ARGB */
        vm_write16(fmt_ea + 4u, (uint16_t)w);
        vm_write16(fmt_ea + 6u, (uint16_t)h);
        vm_write32(fmt_ea + 8u, w * 4u);
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellPamfReaderGetNumberOfSpecificStreams(ppu_context* ctx)
{
    uint32_t st = (uint32_t)(ctx->gpr[4] & 0xFFu);
    /* 0x14 = CELL_PAMF_STREAM_TYPE_VIDEO (20), 0x00 = AVC -> 1 stream;
     * 0x15 = CELL_PAMF_STREAM_TYPE_AUDIO (21) -> 0 streams (lets background
     * .pam loops finish ES setup cleanly without audio codec stalls). */
    ctx->gpr[3] = (st == 0x14u || st == 0x00u) ? 1u : 0u;
}

static void hle_venide_cellPamfReaderGetStreamTypeAndChannel(ppu_context* ctx)
{
    uint32_t type_ea = (uint32_t)ctx->gpr[4];
    uint32_t ch_ea   = (uint32_t)ctx->gpr[5];
    if (type_ea) vm_write8(type_ea, 0u /* CELL_PAMF_STREAM_TYPE_AVC */);
    if (ch_ea)   vm_write8(ch_ea,   0u);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellPamfReaderGetStreamInfo(ppu_context* ctx)
{
    uint32_t info_ea = (uint32_t)ctx->gpr[4];
    uint32_t size    = (uint32_t)ctx->gpr[5];
    if (info_ea && size) {
        std::memset(vm_base + info_ea, 0, size);
        if (size >= 16u) {
            vm_write8(info_ea + 0u, 77u);   /* profileIdc = Main */
            vm_write8(info_ea + 1u, 41u);   /* levelIdc = 4.1 */
            vm_write16(info_ea + 2u, 80u);  /* horizontalSize in MBs (80*16 = 1280) */
            vm_write16(info_ea + 4u, 45u);  /* verticalSize in MBs (45*16 = 720) */
            vm_write8(info_ea + 10u, 1u);   /* frameMbsOnlyFlag */
            vm_write8(info_ea + 12u, 4u);   /* frameRateCode = 29.97fps */
        }
    }
    ctx->gpr[3] = 0;
}

/* ---------------------------------------------------------------------------
 * 7. Leak-free cellSpursEventFlag pool
 *
 * ps3recomp's cellSpurs.c caps EventFlag sync slots at 64 and never frees them
 * in cellSpursEventFlagDetachLv2EventQueue. Dantelion2 allocates transient
 * taskset event flags across heap addresses (65+ distinct EAs by the time
 * m0100 / Setup loads), exhausting the 64-slot table and causing every
 * subsequent CreateTaskset + _cellSpursEventFlagInitialize to fail with
 * CELL_SPURS_TASK_ERROR_NOMEM.
 *
 * This pool uses 512 slots, recycles slots on DetachLv2EventQueue (and evicts
 * idle slots if ever full), operates directly on the 128-byte BE guest struct
 * under spu_lockline_lock, and chains g_spu_line_commit_hook so SPU PUTLLC
 * wakes PPU waiters immediately.
 * ------------------------------------------------------------------------- */
static void venide_jq_on_spu_commit(uint32_t line);

namespace {

static constexpr uint32_t kEfEvents            = 0x00u;
static constexpr uint32_t kEfSpuPendingRecv    = 0x02u;
static constexpr uint32_t kEfSpuUsedSlots      = 0x08u;
static constexpr uint32_t kEfSpuWaitMode       = 0x0Au;
static constexpr uint32_t kEfIsIwl             = 0x0Du;
static constexpr uint32_t kEfDirection         = 0x0Eu;
static constexpr uint32_t kEfClearMode         = 0x0Fu;
static constexpr uint32_t kEfSpuWaitMaskArr    = 0x10u;
static constexpr uint32_t kEfPendingRecvEvt    = 0x30u;
static constexpr uint32_t kEfWaitingTaskId     = 0x50u;
static constexpr uint32_t kEfAddr              = 0x70u;
static constexpr uint32_t kEfGuestSize         = 0x80u;
static constexpr int      kVenideMaxEventFlags = 512;

struct VenideEfSlot {
    std::mutex              mtx;
    std::condition_variable cv;
    uint32_t                ea      = 0;
    bool                    active  = false;
    int                     waiters = 0;
};

// Never destroyed: a game thread may still wait in a slot, and glibc's exit() would wait for it.
static VenideEfSlot* const     g_ef_slots = new VenideEfSlot[kVenideMaxEventFlags];
static std::mutex              g_ef_table_mtx;
static std::atomic<int>        g_ef_ppu_waiters{0};
static void (*g_prev_spu_commit_hook)(uint32_t)  = nullptr;
static void (*g_prev_rsx_release_hook)(uint32_t) = nullptr;
static bool                    g_ef_hooks_installed = false;

static inline uint16_t venide_ef_r16(uint32_t a)
{
    const uint8_t* p = vm_base + a;
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static inline void venide_ef_w16(uint32_t a, uint16_t v)
{
    uint8_t* p = vm_base + a;
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void venide_ef_wake_line(uint32_t line)
{
    if (g_ef_ppu_waiters.load(std::memory_order_acquire) <= 0) return;
    for (int i = 0; i < kVenideMaxEventFlags; i++) {
        VenideEfSlot& s = g_ef_slots[i];
        if (!s.active || (s.ea & ~127u) != line) continue;
        std::lock_guard<std::mutex> lk(s.mtx);
        s.cv.notify_all();
    }
}

static void venide_ef_spu_commit_hook(uint32_t line)
{
    venide_ef_wake_line(line);
    ::venide_jq_on_spu_commit(line);
    if (g_prev_spu_commit_hook) g_prev_spu_commit_hook(line);
}

static void venide_ef_rsx_release_hook(uint32_t line)
{
    venide_ef_wake_line(line);
    if (g_prev_rsx_release_hook) g_prev_rsx_release_hook(line);
}

static void venide_ef_install_hooks_locked()
{
    if (g_ef_hooks_installed) return;
    g_ef_hooks_installed = true;
    if (g_spu_line_commit_hook != venide_ef_spu_commit_hook) {
        g_prev_spu_commit_hook = g_spu_line_commit_hook;
        g_spu_line_commit_hook = venide_ef_spu_commit_hook;
    }
    if (g_rsx_main_release_hook != venide_ef_rsx_release_hook) {
        g_prev_rsx_release_hook = g_rsx_main_release_hook;
        g_rsx_main_release_hook = venide_ef_rsx_release_hook;
    }
}

static VenideEfSlot* venide_ef_get(uint32_t ea, bool create)
{
    std::lock_guard<std::mutex> lk(g_ef_table_mtx);
    venide_ef_install_hooks_locked();
    int free_idx = -1;
    int idle_idx = -1;
    for (int i = 0; i < kVenideMaxEventFlags; i++) {
        if (g_ef_slots[i].active) {
            if (g_ef_slots[i].ea == ea) return &g_ef_slots[i];
            if (idle_idx < 0 && g_ef_slots[i].waiters == 0) idle_idx = i;
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    if (!create) return nullptr;
    int idx = (free_idx >= 0) ? free_idx : idle_idx;
    if (idx < 0) return nullptr;
    g_ef_slots[idx].ea     = ea;
    g_ef_slots[idx].active = true;
    return &g_ef_slots[idx];
}

static int32_t venide_ef_init_impl(uint32_t taskset_ea, uint32_t flag_ea,
                                   uint32_t clear_mode, uint32_t direction)
{
    if (!flag_ea)          return (int32_t)0x80410902u; /* NULL_POINTER */
    if (flag_ea & 0x7Fu)   return (int32_t)0x80410909u; /* ALIGN */

    spu_lockline_lock();
    std::memset(vm_base + flag_ea, 0, kEfGuestSize);
    vm_base[flag_ea + kEfDirection] = (uint8_t)direction;
    vm_base[flag_ea + kEfClearMode] = (uint8_t)clear_mode;
    vm_base[flag_ea + kEfIsIwl]     = 0u;
    uint64_t ts64 = (uint64_t)taskset_ea;
    for (int b = 0; b < 8; b++) {
        vm_base[flag_ea + kEfAddr + b] = (uint8_t)(ts64 >> (56 - 8 * b));
    }
    if (spu_coh_is_reserved(flag_ea & ~127u)) spu_coh_notify_write(flag_ea & ~127u);
    spu_lockline_unlock();

    VenideEfSlot* s = venide_ef_get(flag_ea, true);
    if (!s) return (int32_t)0x80410904u; /* NOMEM */
    return 0;
}

} // namespace

static void hle_venide_cellSpursEventFlagInitialize(ppu_context* ctx)
{
    ctx->gpr[3] = (uint64_t)(int64_t)venide_ef_init_impl(
        (uint32_t)ctx->gpr[3], (uint32_t)ctx->gpr[4],
        (uint32_t)ctx->gpr[5], (uint32_t)ctx->gpr[6]);
}

static void hle_venide_cellSpursEventFlagInitializeInternal(ppu_context* ctx)
{
    /* _cellSpursEventFlagInitialize(spurs, taskset, eventFlag, clearMode, direction) */
    ctx->gpr[3] = (uint64_t)(int64_t)venide_ef_init_impl(
        (uint32_t)ctx->gpr[4], (uint32_t)ctx->gpr[5],
        (uint32_t)ctx->gpr[6], (uint32_t)ctx->gpr[7]);
}

static void hle_venide_cellSpursEventFlagAttachLv2EventQueue(ppu_context* ctx)
{
    uint32_t ea = (uint32_t)ctx->gpr[3];
    if (!ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    venide_ef_get(ea, true);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursEventFlagDetachLv2EventQueue(ppu_context* ctx)
{
    uint32_t ea = (uint32_t)ctx->gpr[3];
    if (!ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    std::lock_guard<std::mutex> lk(g_ef_table_mtx);
    for (int i = 0; i < kVenideMaxEventFlags; i++) {
        if (g_ef_slots[i].active && g_ef_slots[i].ea == ea && g_ef_slots[i].waiters == 0) {
            g_ef_slots[i].active = false;
            g_ef_slots[i].ea     = 0;
            break;
        }
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursEventFlagSet(ppu_context* ctx)
{
    uint32_t ea   = (uint32_t)ctx->gpr[3];
    uint16_t bits = (uint16_t)ctx->gpr[4];
    if (!ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    VenideEfSlot* sync = venide_ef_get(ea, true);
    if (!sync) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410904u; return; }

    uint32_t wake_ts[16];
    uint8_t  wake_tid[16];
    int      wake_n = 0;

    {
        std::lock_guard<std::mutex> lk(sync->mtx);
        spu_lockline_lock();
        uint16_t events    = (uint16_t)(venide_ef_r16(ea + kEfEvents) | bits);
        uint16_t used      = venide_ef_r16(ea + kEfSpuUsedSlots);
        uint16_t wait_mode = venide_ef_r16(ea + kEfSpuWaitMode);
        uint16_t pending   = venide_ef_r16(ea + kEfSpuPendingRecv);
        uint8_t  clear_mod = vm_base[ea + kEfClearMode];
        uint32_t ts_ea     = 0;
        for (int b = 4; b < 8; b++) ts_ea = (ts_ea << 8) | vm_base[ea + kEfAddr + b];
        uint16_t consumed  = 0;

        for (int s = 0; s < 16; s++) {
            uint16_t sbit = (uint16_t)(0x8000u >> s);
            if (!(used & sbit) || (pending & sbit)) continue;
            uint16_t mask = venide_ef_r16(ea + kEfSpuWaitMaskArr + (uint32_t)(s * 2));
            bool met = (wait_mode & sbit) ? ((events & mask) == mask) : ((events & mask) != 0);
            if (!met) continue;
            uint16_t recv = (uint16_t)(events & mask);
            venide_ef_w16(ea + kEfPendingRecvEvt + (uint32_t)(s * 2), recv);
            pending |= sbit;
            if (clear_mod == 0u) consumed |= recv;
            if (ts_ea && wake_n < 16) {
                wake_ts[wake_n]  = ts_ea;
                wake_tid[wake_n] = vm_base[ea + kEfWaitingTaskId + s];
                wake_n++;
            }
        }
        events = (uint16_t)(events & ~consumed);
        venide_ef_w16(ea + kEfEvents, events);
        venide_ef_w16(ea + kEfSpuPendingRecv, pending);
        if (spu_coh_is_reserved(ea & ~127u)) spu_coh_notify_write(ea & ~127u);
        spu_lockline_unlock();
        sync->cv.notify_all();
    }
    for (int i = 0; i < wake_n; i++) {
        spu_taskset_signal_task(wake_ts[i], wake_tid[i]);
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursEventFlagWait(ppu_context* ctx)
{
    uint32_t ea      = (uint32_t)ctx->gpr[3];
    uint32_t bits_ea = (uint32_t)ctx->gpr[4];
    uint32_t mode    = (uint32_t)ctx->gpr[5];
    if (!ea || !bits_ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    VenideEfSlot* sync = venide_ef_get(ea, true);
    if (!sync) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410903u; return; }

    uint16_t pattern = vm_read16(bits_ea);
    uint16_t current = 0;

    {
        std::unique_lock<std::mutex> lk(sync->mtx);
        sync->waiters++;
        g_ef_ppu_waiters.fetch_add(1, std::memory_order_seq_cst);
        uint32_t wait_ticks = 0;
        for (;;) {
            current = vm_read16(ea + kEfEvents);
            bool met = (mode == 1u /* AND */)
                ? ((current & pattern) == pattern)
                : ((current & pattern) != 0u);
            if (met) break;
            sync->cv.wait_for(lk, std::chrono::milliseconds(2));
            wait_ticks++;
            if (wait_ticks == 1500u || (wait_ticks > 1500u && (wait_ticks % 2500u) == 0u)) {
                std::fprintf(stderr,
                    "[venide/ef] STILL WAITING ea=0x%08X pat=0x%04X cur=0x%04X mode=%u ticks=%u\n",
                    ea, (unsigned)pattern, (unsigned)current, mode, wait_ticks);
            }
        }
        g_ef_ppu_waiters.fetch_sub(1, std::memory_order_seq_cst);
        sync->waiters--;

        vm_write16(bits_ea, current);
        if (vm_read8(ea + kEfClearMode) == 0u /* CLEAR_AUTO */) {
            uint16_t recv = (mode == 1u) ? pattern : (uint16_t)(current & pattern);
            spu_lockline_lock();
            venide_ef_w16(ea + kEfEvents, (uint16_t)(venide_ef_r16(ea + kEfEvents) & ~recv));
            if (spu_coh_is_reserved(ea & ~127u)) spu_coh_notify_write(ea & ~127u);
            spu_lockline_unlock();
        }
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursEventFlagTryWait(ppu_context* ctx)
{
    uint32_t ea      = (uint32_t)ctx->gpr[3];
    uint32_t bits_ea = (uint32_t)ctx->gpr[4];
    uint32_t mode    = (uint32_t)ctx->gpr[5];
    if (!ea || !bits_ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    VenideEfSlot* sync = venide_ef_get(ea, true);
    if (!sync) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410903u; return; }

    uint16_t pattern = vm_read16(bits_ea);
    std::lock_guard<std::mutex> lk(sync->mtx);
    uint16_t current = vm_read16(ea + kEfEvents);
    bool met = (mode == 1u) ? ((current & pattern) == pattern) : ((current & pattern) != 0u);
    if (!met) {
        ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x8041090Au; /* BUSY */
        return;
    }
    vm_write16(bits_ea, current);
    if (vm_read8(ea + kEfClearMode) == 0u) {
        uint16_t recv = (mode == 1u) ? pattern : (uint16_t)(current & pattern);
        spu_lockline_lock();
        venide_ef_w16(ea + kEfEvents, (uint16_t)(venide_ef_r16(ea + kEfEvents) & ~recv));
        if (spu_coh_is_reserved(ea & ~127u)) spu_coh_notify_write(ea & ~127u);
        spu_lockline_unlock();
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellSpursEventFlagClear(ppu_context* ctx)
{
    uint32_t ea   = (uint32_t)ctx->gpr[3];
    uint16_t bits = (uint16_t)ctx->gpr[4];
    if (!ea) { ctx->gpr[3] = (uint64_t)(int64_t)(int32_t)0x80410902u; return; }
    VenideEfSlot* sync = venide_ef_get(ea, true);
    if (sync) {
        std::lock_guard<std::mutex> lk(sync->mtx);
        spu_lockline_lock();
        venide_ef_w16(ea + kEfEvents, (uint16_t)(venide_ef_r16(ea + kEfEvents) & ~bits));
        if (spu_coh_is_reserved(ea & ~127u)) spu_coh_notify_write(ea & ~127u);
        spu_lockline_unlock();
    }
    ctx->gpr[3] = 0;
}

/* ---------------------------------------------------------------------------
 * 8. cellOskDialog -> native keyboard typing (Pilot Name / Team Name / ...)
 *
 * ACV/ACVD call cellOskDialogLoadAsync directly without cellOskDialogInit and
 * listen on cellSysutil slot 3 for CELL_SYSUTIL_OSKDIALOG_LOADED (0x502),
 * FINISHED (0x503), and UNLOADED (0x504). The player types on the host
 * keyboard (venide_input text entry); FINISHED is queued from the title's own
 * cellSysutilCheckCallback poll once they press Enter or Esc.
 * VENIDE_OSK_TEXT, or a run with no window, answers at once instead so
 * unattended runs (PAD_FILE benchmarks) never wait on a keyboard.
 * ------------------------------------------------------------------------- */
static uint16_t g_osk_text[513];          /* host-endian UTF-16 answer */
static uint32_t g_osk_len    = 0;
static uint32_t g_osk_limit  = 32;
static int32_t  g_osk_result = 0;         /* CELL_OSKDIALOG_INPUT_FIELD_RESULT_* */
static bool     g_osk_typing = false;
static bool     g_osk_abort  = false;

static void venide_osk_queue_all(uint32_t status)
{
    for (int slot = 0; slot < 4; slot++) {
        cellSysutilQueueEvent(slot, status, 0);
    }
}

static void venide_osk_read16(uint32_t ea, uint16_t out[513])
{
    uint32_t n = 0;
    for (; ea && n < 512u; n++) {
        if (!(out[n] = vm_read16(ea + n * 2u))) break;
    }
    out[n] = 0;
}

/* Collect a finished entry. Runs on the guest thread only. */
static void venide_osk_collect(void)
{
    const bool ok = venide_input_text_state() == VENIDE_TEXT_OK;
    g_osk_len    = venide_input_text_end(g_osk_text, g_osk_limit);
    g_osk_result = g_osk_abort ? 2 /* ABORT */
                 : !ok         ? 1 /* CANCELED */
                 : g_osk_len   ? 0 /* OK */
                               : 3 /* NO_INPUT_TEXT */;
    g_osk_typing = false;
    std::printf("[venide/osk] entry finished: result=%d len=%u\n", g_osk_result, g_osk_len);
    venide_osk_queue_all(0x0503u /* CELL_SYSUTIL_OSKDIALOG_FINISHED */);
}

static void venide_osk_pump(void)
{
    if (g_osk_typing && venide_input_text_state() != VENIDE_TEXT_TYPING) venide_osk_collect();
}

static void hle_venide_cellOskDialogLoadAsync(ppu_context* ctx)
{
    uint32_t info_ea = (uint32_t)ctx->gpr[5];
    uint32_t limit   = info_ea ? vm_read32(info_ea + 8u) : 32u;
    if (limit == 0) limit = 32u;
    if (limit > 512u) limit = 512u;
    g_osk_limit = limit;
    g_osk_abort = false;

    static uint16_t prompt[513], init_txt[513];
    venide_osk_read16(info_ea ? vm_read32(info_ea + 0u) : 0u, prompt);
    venide_osk_read16(info_ea ? vm_read32(info_ea + 4u) : 0u, init_txt);

    const char* env_txt = std::getenv("VENIDE_OSK_TEXT");
    const bool  scripted = env_txt && env_txt[0];
    venide_osk_queue_all(0x0502u /* CELL_SYSUTIL_OSKDIALOG_LOADED */);
    if (!scripted && venide_input_text_begin(prompt, init_txt, limit)) {
        g_osk_typing = true;
        cellSysutil_set_osk_pump(venide_osk_pump);
        std::printf("[venide/osk] LoadAsync(limit=%u): type in the game window, Enter = OK, Esc = cancel\n", limit);
    } else {
        /* Unattended: the scripted text, else the title's own default, else "Raven". */
        const char* fallback = scripted ? env_txt : "Raven";
        g_osk_len = 0;
        if (scripted || !init_txt[0]) {
            for (; fallback[g_osk_len] && g_osk_len < limit; g_osk_len++)
                g_osk_text[g_osk_len] = (uint16_t)(unsigned char)fallback[g_osk_len];
        } else {
            for (; init_txt[g_osk_len] && g_osk_len < limit; g_osk_len++)
                g_osk_text[g_osk_len] = init_txt[g_osk_len];
        }
        g_osk_result = 0;
        g_osk_typing = false;
        std::printf("[venide/osk] LoadAsync(limit=%u) answered unattended (len=%u)\n", limit, g_osk_len);
        venide_osk_queue_all(0x0503u /* CELL_SYSUTIL_OSKDIALOG_FINISHED */);
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellOskDialogAbort(ppu_context* ctx)
{
    if (g_osk_typing) {
        g_osk_abort = true;
        venide_input_text_cancel(); /* the pump then reports FINISHED */
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_cellOskDialogUnloadAsync(ppu_context* ctx)
{
    if (g_osk_typing) { /* unloaded under the player's hands: same as an abort */
        g_osk_abort = true;
        venide_input_text_cancel();
        venide_osk_collect();
    }
    uint32_t res_ea = (uint32_t)ctx->gpr[3];
    if (res_ea) {
        uint32_t len    = g_osk_result == 0 ? g_osk_len : 0u;
        uint32_t str_ea = vm_read32(res_ea + 8u);
        vm_write32(res_ea + 0u, (uint32_t)g_osk_result);
        vm_write32(res_ea + 4u, len);
        if (str_ea) {
            for (uint32_t i = 0; i < len; i++) vm_write16(str_ea + i * 2u, g_osk_text[i]);
            vm_write16(str_ea + len * 2u, 0);
        }
        std::printf("[venide/osk] UnloadAsync -> result=%d len=%u\n", g_osk_result, len);
    }
    venide_osk_queue_all(0x0504u /* CELL_SYSUTIL_OSKDIALOG_UNLOADED */);
    ctx->gpr[3] = 0;
}

static void hle_venide_cellOskDialogOk(ppu_context* ctx)
{
    ctx->gpr[3] = 0;
}

/* ---------------------------------------------------------------------------
 * 9. cellSpursJq (AppJobQueue + EdgeGeometry_JobQueue)
 *
 * ACV/ACVD run:
 *  - AppJobQueue (PPU-pushed animation/IK/TOD/collision jobs via Port2)
 *  - EdgeGeometry_JobQueue (SPU-pushed Edge Geometry mesh jobs from
 *    DLGfxCommandDispatcher_Ps3Spu via cellSpursJobQueuePortCopyPushJob)
 *
 * We populate the real guest CellSpursJobQueue + CellSpursJobQueuePort
 * lockline structures (with isSubmitWithEntryLock=1 so SPU pushers take the
 * simple ring path), run a background worker woken by g_spu_line_commit_hook
 * to dispatch SPU-pushed Edge Geometry jobs via spu_workload_dispatch_job(),
 * and signal CellSpursJobQueueSemaphore on completion.
 * ------------------------------------------------------------------------- */
extern "C" void spurs_job_set_spu_num(uint32_t n);

static std::mutex              g_jq_mu;
static std::mutex              g_jq_pop_mu;
static std::mutex              g_jq_worker_mu;
// Never destroyed: the workers wait on it for good, and glibc's exit() would wait for them.
static std::condition_variable& g_jq_worker_cv = *new std::condition_variable;
static std::atomic<bool>       g_jq_worker_started{false};
static std::atomic<uint64_t>   g_jq_epoch{0};
static std::atomic<int>        g_jq_waiters{0};
static std::atomic<int>        g_jq_slot_count{0};
static std::atomic<uint64_t>   g_jq_spu_jobs_run{0};
static std::atomic<uint64_t>   g_jq_spu_jobs_us{0};

static inline void venide_cpu_pause()
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("yield");
#endif
}

static std::atomic<uint64_t> g_jq_qdepth_sum{0};
static std::atomic<uint64_t> g_jq_qdepth_max{0};
static std::atomic<int>      g_jq_in_flight{0};
static std::atomic<uint64_t> g_jq_in_flight_sum{0};

extern "C" void venide_jq_get_perf(uint64_t* jobs_out, uint64_t* us_out)
{
    if (jobs_out) *jobs_out = g_jq_spu_jobs_run.load(std::memory_order_relaxed);
    if (us_out)   *us_out   = g_jq_spu_jobs_us.load(std::memory_order_relaxed);
}

extern "C" void venide_jq_get_qstats(uint64_t* qsum, uint64_t* qmax, uint64_t* ifsum)
{
    if (qsum)  *qsum  = g_jq_qdepth_sum.exchange(0, std::memory_order_relaxed);
    if (qmax)  *qmax  = g_jq_qdepth_max.exchange(0, std::memory_order_relaxed);
    if (ifsum) *ifsum = g_jq_in_flight_sum.exchange(0, std::memory_order_relaxed);
}

struct VenideJqSlot {
    bool     active    = false;
    uint32_t jq_ea     = 0;
    uint32_t ring_ea   = 0;
    uint16_t depth     = 0;
    uint32_t port_ea   = 0;
    uint32_t desc_buf  = 0;
    uint16_t size_desc = 0;
    uint16_t num_desc  = 0;
};
static constexpr int kVenideMaxJq = 16;
static VenideJqSlot g_jq_slots[kVenideMaxJq];

static inline uint32_t venide_jq_r32(uint32_t a)
{
    const uint8_t* p = vm_base + a;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}
static inline void venide_jq_w16(uint32_t a, uint16_t v)
{
    uint8_t* p = vm_base + a;
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static inline void venide_jq_w32(uint32_t a, uint32_t v)
{
    uint8_t* p = vm_base + a;
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void venide_jq_run_one_job(uint32_t job_ea, uint32_t size_job)
{
    if (!job_ea) return;
    uint32_t ea_bin   = (uint32_t)(vm_read64(job_ea + 0x00u) & ~1ull);
    uint32_t size_bin = (uint32_t)vm_read16(job_ea + 0x08u) << 4;
    if (!ea_bin || !size_bin || size_bin > 256u * 1024u) return;

    int rc = spu_workload_dispatch_job(vm_base + ea_bin, size_bin, job_ea,
                                       size_job ? size_job : 256u);
    static int s_jq_log = 0;
    if (s_jq_log < 16) {
        std::fprintf(stderr,
            "[venide/jq] dispatch_job#%d(job=0x%08X bin=0x%08X+%u sz=%u) -> %d\n",
            s_jq_log, job_ea, ea_bin, size_bin, size_job, rc);
        s_jq_log++;
    }
}

static void venide_jq_signal_sem(uint32_t sem_ea)
{
    if (!sem_ea) return;
    uint32_t wake_waiter = 0;
    spu_lockline_lock_ea(sem_ea);
    uint32_t w0  = venide_jq_r32(sem_ea + 0x00u);
    int32_t  cnt = ((int32_t)(w0 << 3)) >> 3;
    cnt += 1;
    if ((w0 & 0x80000000u) != 0u && cnt >= 0) {
        wake_waiter = venide_jq_r32(sem_ea + 0x04u);
        venide_jq_w32(sem_ea + 0x00u, (uint32_t)cnt & 0x1FFFFFFFu);
    } else {
        venide_jq_w32(sem_ea + 0x00u, (w0 & 0xE0000000u) | ((uint32_t)cnt & 0x1FFFFFFFu));
    }
    if (spu_coh_is_reserved(sem_ea & ~127u)) spu_coh_notify_write(sem_ea & ~127u);
    spu_lockline_unlock_ea(sem_ea);
    if (wake_waiter) {
        spu_taskset_signal_task(wake_waiter & ~0x7Fu, wake_waiter & 0x7Fu);
    }
}

static inline void venide_jq_read_hdr(uint32_t jq_ea, uint16_t& pop_idx, uint16_t& push_idx, uint8_t& flags)
{
    uint64_t hdr = __atomic_load_n(reinterpret_cast<const uint64_t*>(vm_base + jq_ea), __ATOMIC_ACQUIRE);
    pop_idx  = (uint16_t)(((hdr & 0xFFu) << 8) | ((hdr >> 8) & 0xFFu));
    push_idx = (uint16_t)((((hdr >> 16) & 0xFFu) << 8) | ((hdr >> 24) & 0xFFu));
    flags    = (uint8_t)(hdr >> 56);
}

static bool venide_jq_pop_one(const VenideJqSlot& slot,
                              uint32_t& job_ea_out, uint32_t& sz_job_out,
                              uint32_t& sem_ea_out, uint16_t& pop_idx_out)
{
    if (!slot.active || !slot.jq_ea || !slot.ring_ea || !slot.depth) return false;

    /* Fast lock-free emptiness + entry-landed check before taking g_jq_pop_mu.
     * The SPU pusher commits push_idx via PUTLLC before DMAing the 8-byte ring
     * entry, so checking entry_ptr before locking prevents a worker from holding
     * g_jq_pop_mu (or calling sched_yield under it) while the DMA is in flight. */
    {
        uint16_t pi = 0, pui = 0;
        uint8_t  fl = 0;
        venide_jq_read_hdr(slot.jq_ea, pi, pui, fl);
        if (pi == pui && ((fl & 0x20u) != 0u) == ((fl & 0x40u) != 0u)) return false;
        if (pi >= slot.depth) return false;
        uint64_t raw0 = __atomic_load_n(
            reinterpret_cast<const uint64_t*>(vm_base + slot.ring_ea + (uint32_t)pi * 8u),
            __ATOMIC_ACQUIRE);
        if (raw0 == 0) return false;
    }

    std::lock_guard<std::mutex> pop_lk(g_jq_pop_mu);

    uint16_t pop_idx = 0, push_idx = 0;
    uint8_t  flags   = 0;
    venide_jq_read_hdr(slot.jq_ea, pop_idx, push_idx, flags);

    bool push_wrap = (flags & 0x20u) != 0u;
    bool pop_wrap  = (flags & 0x40u) != 0u;
    if (pop_idx == push_idx && push_wrap == pop_wrap) return false;
    if (pop_idx >= slot.depth) return false;

    /* Use a single atomic 64-bit load/store so we never tear the 8-byte ring
     * entry (job_ea in low 32 bits, sem_ea in high 32). If the next slot's DMA
     * has not landed yet, release g_jq_pop_mu immediately and let the caller
     * retry rather than yielding while holding the mutex. */
    uint32_t entry_ea = slot.ring_ea + (uint32_t)pop_idx * 8u;
    uint64_t* entry_ptr = reinterpret_cast<uint64_t*>(vm_base + entry_ea);
    uint64_t raw = __atomic_load_n(entry_ptr, __ATOMIC_ACQUIRE);
    if (raw == 0) return false;
    uint64_t entry = __builtin_bswap64(raw);
    if ((entry & 0xFFFFFFF0ull) == 0) return false;

    uint32_t qd = (push_idx >= pop_idx) ? (uint32_t)(push_idx - pop_idx)
                                        : (uint32_t)(slot.depth - pop_idx + push_idx);
    if (qd == 0 && push_wrap != pop_wrap) qd = slot.depth;
    g_jq_qdepth_sum.fetch_add(qd, std::memory_order_relaxed);
    uint64_t pm = g_jq_qdepth_max.load(std::memory_order_relaxed);
    if (qd > pm) g_jq_qdepth_max.store(qd, std::memory_order_relaxed);

    __atomic_store_n(entry_ptr, 0ull, __ATOMIC_RELEASE);

    uint16_t next_pop = (uint16_t)(pop_idx + 1u);
    bool wrapped = false;
    if (next_pop >= slot.depth) {
        next_pop = 0;
        wrapped = true;
    }
    spu_lockline_lock_ea(slot.jq_ea);
    venide_jq_w16(slot.jq_ea + 0x00u, next_pop);
    if (wrapped) vm_base[slot.jq_ea + 0x07u] ^= 0x40u;
    if (spu_coh_is_reserved(slot.jq_ea & ~127u))
        spu_coh_notify_write(slot.jq_ea & ~127u);
    spu_lockline_unlock_ea(slot.jq_ea);

    uint32_t sz_code = (uint32_t)((entry & 0xFu) >> 1);
    job_ea_out  = (uint32_t)(entry & 0xFFFFFFF0ull);
    sz_job_out  = sz_code ? (sz_code << 7) : 64u;
    sem_ea_out  = (uint32_t)(entry >> 32) & ~0x7Fu;
    pop_idx_out = pop_idx;
    return true;
}

extern "C" int  cellGcm_fifo_is_parked(void);
extern "C" void cellGcm_fifo_kick_notify(void);
extern "C" void spu_float_mode_pin_thread(void);

static bool venide_jq_drain_slot(const VenideJqSlot& slot)
{
    bool ran_any = false;
    static int s_perf = -1;
    if (s_perf < 0) { const char* e = std::getenv("VENIDE_PERF"); s_perf = (e && *e && *e != '0') ? 1 : 0; }
    for (;;) {
        uint32_t job_ea = 0, sz_job = 0, sem_ea = 0;
        uint16_t pop_idx = 0;
        if (!venide_jq_pop_one(slot, job_ea, sz_job, sem_ea, pop_idx)) break;
        ran_any = true;

        uint64_t n = g_jq_spu_jobs_run.fetch_add(1, std::memory_order_relaxed);
        if (n < 16 || (n % 5000) == 0) {
            std::fprintf(stderr,
                "[venide/jq-spu] run#%llu jq=0x%08X pop=%u job=0x%08X sz=%u sem=0x%08X\n",
                (unsigned long long)n, slot.jq_ea, pop_idx, job_ea, sz_job, sem_ea);
        }

        if (s_perf) {
            int infl = g_jq_in_flight.fetch_add(1, std::memory_order_relaxed) + 1;
            g_jq_in_flight_sum.fetch_add((uint64_t)infl, std::memory_order_relaxed);
            auto t0 = std::chrono::steady_clock::now();
            venide_jq_run_one_job(job_ea, sz_job);
            auto dt = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - t0).count();
            g_jq_in_flight.fetch_sub(1, std::memory_order_relaxed);
            g_jq_spu_jobs_us.fetch_add((uint64_t)dt, std::memory_order_relaxed);
        } else {
            venide_jq_run_one_job(job_ea, sz_job);
        }
        if (sem_ea) venide_jq_signal_sem(sem_ea);
        /* Edge Geometry jobs patch RSX JTS (jump-to-self) holes; wake the FIFO
         * walker immediately if it is parked instead of waiting up to 4 ms. */
        if (cellGcm_fifo_is_parked()) cellGcm_fifo_kick_notify();
    }
    return ran_any;
}

static bool venide_jq_any_pending(int nslots)
{
    for (int i = 0; i < nslots; i++) {
        const VenideJqSlot& s = g_jq_slots[i];
        if (!s.active || !s.jq_ea) continue;
        uint16_t pi = 0, pui = 0;
        uint8_t  fl = 0;
        venide_jq_read_hdr(s.jq_ea, pi, pui, fl);
        if (pi != pui || ((fl & 0x20u) != 0u) != ((fl & 0x40u) != 0u)) return true;
    }
    return false;
}

static void venide_jq_worker_loop(uint32_t worker_id)
{
#ifdef __linux__
    {
        char tname[16];
        std::snprintf(tname, sizeof tname, "jq-w%u", worker_id);
        pthread_setname_np(pthread_self(), tname);
    }
#endif
    spurs_job_set_spu_num(worker_id < 6u ? worker_id : 5u);
    /* Dedicated SPU-only worker thread: pin MXCSR to RZ+FTZ+DAZ once so
     * spu_run_with_halt skips stmxcsr/ldmxcsr on every Edge Geometry job. */
    spu_float_mode_pin_thread();
    auto last_active = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    unsigned idle_spins = 0;
    for (;;) {
        uint64_t seen_epoch = g_jq_epoch.load(std::memory_order_acquire);
        int nslots = g_jq_slot_count.load(std::memory_order_acquire);
        bool ran_any = false;
        for (int i = 0; i < nslots; i++) {
            const VenideJqSlot snap = g_jq_slots[i];
            if (snap.active && venide_jq_drain_slot(snap)) ran_any = true;
        }
        if (ran_any) {
            last_active = std::chrono::steady_clock::now();
            idle_spins = 0;
            continue;
        }
        /* Poll briefly without hitting clock_gettime on every iteration, then
         * park cleanly on the CV so idle workers do not contend with spu_0001
         * for SMT execution ports. */
        if ((++idle_spins & 31u) != 0u ||
            std::chrono::steady_clock::now() - last_active < std::chrono::microseconds(200)) {
            for (int p = 0; p < 64; p++) venide_cpu_pause();
            continue;
        }
        idle_spins = 0;
        std::unique_lock<std::mutex> lk(g_jq_worker_mu);
        g_jq_waiters.fetch_add(1, std::memory_order_acq_rel);
        g_jq_worker_cv.wait_for(lk, std::chrono::milliseconds(1), [&]() {
            return g_jq_epoch.load(std::memory_order_acquire) != seen_epoch ||
                   venide_jq_any_pending(g_jq_slot_count.load(std::memory_order_acquire));
        });
        g_jq_waiters.fetch_sub(1, std::memory_order_acq_rel);
    }
}

static void venide_jq_ensure_worker()
{
    {
        std::lock_guard<std::mutex> lk(g_ef_table_mtx);
        venide_ef_install_hooks_locked();
    }
    bool expected = false;
    if (g_jq_worker_started.compare_exchange_strong(expected, true)) {
        /* ACV allocates EdgeGeomOutputBufferInfo.ringInfo[0..3] (per-SPU) plus
         * atomic sharedInfo (used when ringInfo[4..5] are empty). Using 6 workers
         * on 12+ logical-CPU hosts saturates Edge Geometry without exceeding the
         * 6-slot Edge ringInfo table (workers 4..5 atomically share sharedInfo). */
        unsigned hc = std::thread::hardware_concurrency();
        uint32_t nworkers = (hc >= 12u) ? 6u : (hc >= 8u) ? 4u : 3u;
        if (const char* e = std::getenv("VENIDE_JQ_WORKERS"); e && *e) {
            long v = std::strtol(e, nullptr, 10);
            if (v >= 1 && v <= 8) nworkers = (uint32_t)v;
        }
        std::fprintf(stderr, "[venide/jq] starting %u SPU JobQueue worker(s)\n", nworkers);
        for (uint32_t w = 0; w < nworkers; w++) {
            std::thread(venide_jq_worker_loop, w).detach();
        }
    }
}

static void venide_jq_on_spu_commit(uint32_t line)
{
    if (!g_jq_worker_started.load(std::memory_order_acquire)) return;
    int nslots = g_jq_slot_count.load(std::memory_order_acquire);
    for (int i = 0; i < nslots; i++) {
        if (g_jq_slots[i].active && (g_jq_slots[i].jq_ea & ~127u) == line) {
            g_jq_epoch.fetch_add(1, std::memory_order_release);
            if (g_jq_waiters.load(std::memory_order_acquire) > 0) {
                { std::lock_guard<std::mutex> lk(g_jq_worker_mu); }
                g_jq_worker_cv.notify_all();
            }
            return;
        }
    }
}

static void hle_venide_jq_ok(ppu_context* ctx)
{
    ctx->gpr[3] = 0;
}

static void hle_venide_jq_create(ppu_context* ctx)
{
    /* _cellSpursCreateJobQueue(rev, sdkVer, spurs, jq, attr, name, ring, depth, ...) */
    uint32_t jq_ea   = (uint32_t)ctx->gpr[6];
    uint32_t name_ea = (uint32_t)ctx->gpr[8];
    uint32_t ring_ea = (uint32_t)ctx->gpr[9];
    uint32_t depth   = (uint32_t)ctx->gpr[10];
    if (depth > 0x8000u) depth = 0x8000u;

    const char* name = name_ea ? (const char*)(vm_base + name_ea) : "";
    std::printf("[venide/jq] CreateJobQueue(jq=0x%08X name=\"%.32s\" ring=0x%08X depth=%u)\n",
                jq_ea, name, ring_ea, depth);

    if (jq_ea) {
        std::memset(vm_base + jq_ea, 0, 0x600u);
        if (ring_ea && depth) {
            std::memset(vm_base + ring_ea, 0, (size_t)depth * 8u);
        }
        vm_write32(jq_ea + 0x10u, ring_ea);
        vm_write16(jq_ea + 0x14u, (uint16_t)depth);
        vm_write16(jq_ea + 0x16u, (uint16_t)depth);
        vm_write8 (jq_ea + 0x7Au, 1u); /* isSubmitWithEntryLock = 1 -> simple ring path (0x14980) */
        std::memset(vm_base + jq_ea + 0x580u, 0xFF, 0x80u); /* enable all portIds */

        venide_jq_ensure_worker();
        std::lock_guard<std::mutex> lk(g_jq_mu);
        for (int i = 0; i < kVenideMaxJq; i++) {
            if (!g_jq_slots[i].active || g_jq_slots[i].jq_ea == jq_ea) {
                g_jq_slots[i].jq_ea   = jq_ea;
                g_jq_slots[i].ring_ea = ring_ea;
                g_jq_slots[i].depth   = (uint16_t)depth;
                g_jq_slots[i].active  = true;
                int cur = g_jq_slot_count.load(std::memory_order_relaxed);
                if (i + 1 > cur) g_jq_slot_count.store(i + 1, std::memory_order_release);
                break;
            }
        }
    }
    ctx->gpr[3] = 0;
}

extern "C" int64_t sys_memory_allocate(ppu_context* ctx);

static void hle_venide_jq_port_init_desc(ppu_context* ctx)
{
    /* cellSpursJobQueuePortInitializeWithDescriptorBuffer(port, jq, buf, sizeDesc, numDesc, isStatic) */
    uint32_t port_ea   = (uint32_t)ctx->gpr[3];
    uint32_t jq_ea     = (uint32_t)ctx->gpr[4];
    uint32_t desc_buf  = (uint32_t)ctx->gpr[5];
    uint32_t size_desc = (uint32_t)ctx->gpr[6];
    uint32_t num_desc  = (uint32_t)ctx->gpr[7];

    /* Expand tiny SPU descriptor buffers (ACV uses numDesc=43 on a 1632-entry
     * EdgeGeometry_JobQueue ring, forcing spu_0001 into a stop-and-wait
     * PortTrySync spin barrier every 43 jobs). A street scene queues up to ~800,
     * so 512 still stalled it. Override with VENIDE_JQ_DESC_COUNT=0 to keep the
     * original count. */
    uint32_t want_desc = 1024u;
    if (const char* e = std::getenv("VENIDE_JQ_DESC_COUNT"); e && *e) {
        long v = std::strtol(e, nullptr, 10);
        want_desc = (v >= 0 && v <= 1024) ? (uint32_t)v : 0u;
    }
    uint16_t ring_depth = 0;
    {
        std::lock_guard<std::mutex> lk(g_jq_mu);
        for (int i = 0; i < kVenideMaxJq; i++) {
            if (g_jq_slots[i].active && g_jq_slots[i].jq_ea == jq_ea) {
                ring_depth = g_jq_slots[i].depth;
                break;
            }
        }
    }
    if (port_ea && want_desc > num_desc && size_desc > 0 && size_desc <= 512u &&
        ring_depth >= want_desc) {
        uint32_t bytes = ((want_desc * size_desc) + 0xFFFFu) & ~0xFFFFu;
        ppu_context alloc_ctx{};
        alloc_ctx.gpr[3] = bytes;
        alloc_ctx.gpr[4] = 0x200u; /* SYS_MEMORY_PAGE_SIZE_64K */
        alloc_ctx.gpr[5] = port_ea + 0x70u;
        if (sys_memory_allocate(&alloc_ctx) == 0) {
            uint32_t new_buf = vm_read32(port_ea + 0x70u);
            if (new_buf) {
                std::printf("[venide/jq] expanded desc buffer %u -> %u (%u KiB @ 0x%08X)\n",
                            num_desc, want_desc, bytes >> 10, new_buf);
                desc_buf = new_buf;
                num_desc = want_desc;
            }
        }
    }

    std::printf("[venide/jq] PortInitWithDescBuf(port=0x%08X jq=0x%08X buf=0x%08X sz=%u num=%u)\n",
                port_ea, jq_ea, desc_buf, size_desc, num_desc);

    if (port_ea) {
        std::memset(vm_base + port_ea, 0, 0x80u);
        vm_write32(port_ea + 0x18u, desc_buf);
        vm_write16(port_ea + 0x1Cu, (uint16_t)num_desc);
        vm_write16(port_ea + 0x1Eu, (uint16_t)size_desc);
        vm_write32(port_ea + 0x20u, jq_ea);
        vm_write32(port_ea + 0x24u, 0u); /* portId = 0 */

        std::lock_guard<std::mutex> lk(g_jq_mu);
        for (int i = 0; i < kVenideMaxJq; i++) {
            if (g_jq_slots[i].active && g_jq_slots[i].jq_ea == jq_ea) {
                g_jq_slots[i].port_ea   = port_ea;
                g_jq_slots[i].desc_buf  = desc_buf;
                g_jq_slots[i].size_desc = (uint16_t)size_desc;
                g_jq_slots[i].num_desc  = (uint16_t)num_desc;
                break;
            }
        }
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_jq_copy_push_job(ppu_context* ctx)
{
    /* _cellSpursJobQueuePort2CopyPushJobBody(port, job, sizeJob, maxSize, tag, isBlocking) */
    uint32_t job_ea   = (uint32_t)ctx->gpr[4];
    uint32_t size_job = (uint32_t)ctx->gpr[5];
    std::lock_guard<std::mutex> lk(g_jq_mu);
    venide_jq_run_one_job(job_ea, size_job);
    ctx->gpr[3] = 0;
}

static void hle_venide_jq_push_job_list(ppu_context* ctx)
{
    /* _cellSpursJobQueuePort2PushJobListBody(port, jobList, tag, flags) */
    uint32_t list_ea = (uint32_t)ctx->gpr[4];
    if (list_ea) {
        uint32_t num_jobs = vm_read32(list_ea + 0x00u);
        uint32_t sz_job   = vm_read32(list_ea + 0x04u);
        uint32_t arr_ea   = (uint32_t)vm_read64(list_ea + 0x08u);
        if (arr_ea && sz_job && num_jobs <= 1024u) {
            std::lock_guard<std::mutex> lk(g_jq_mu);
            for (uint32_t i = 0; i < num_jobs; i++) {
                venide_jq_run_one_job(arr_ea + i * sz_job, sz_job);
            }
        }
    }
    ctx->gpr[3] = 0;
}

static void hle_venide_jq_port2_sync(ppu_context* ctx)
{
    ctx->gpr[3] = 0;
}

/* ---------------------------------------------------------------------------
 * 10. Mouse & Keyboard input overrides (cellPadGetData + cellKbRead)
 *
 * Delegates physical gamepad polling, hotplug, rumble, and packet freshness
 * to ps3recomp's cellPadGetData(), then merges Venide's configurable KB+M
 * bindings and mouse-look right stick into port 0 when len > 0.
 * Also implements cellKbRead (0xFF0A21B7, the PS3 SDK entry point for reading
 * CellKbData) and flushes host USB HID key events into cellKb.
 * ------------------------------------------------------------------------- */
static void hle_venide_cellPadGetData(ppu_context* ctx)
{
    uint32_t port_no = (uint32_t)ctx->gpr[3];
    uint32_t data_ea = (uint32_t)ctx->gpr[4];
    int32_t rc = cellPadGetData(port_no, (void*)(uintptr_t)data_ea);
    if (rc == 0 && port_no == 0 && data_ea && venide_input_is_enabled()) {
        int32_t len = (int32_t)vm_read32(data_ea);
        if (len > 0) {
            venide_input_merge_pad(data_ea, len);
        }
    }
    ctx->gpr[3] = (uint64_t)(int64_t)rc;
}

static void hle_venide_cellKbRead(ppu_context* ctx)
{
    venide_input_flush_kb();
    uint32_t port_no = (uint32_t)ctx->gpr[3];
    uint32_t data_ea = (uint32_t)ctx->gpr[4];
    int32_t rc = cellKbGetData(port_no, (void*)(uintptr_t)data_ea);
    ctx->gpr[3] = (uint64_t)(int64_t)rc;
}

extern "C" void venide_hle_register_common(void)
{
    ps3_hle_register_ctx(0x15BAE46Bu, "_cellGcmInitBody",            hle_venide_cellGcmInitBody);
    ps3_hle_register_ctx(0xF52639EAu, "cellGameBootCheck",           hle_venide_cellGameBootCheck);
    ps3_hle_register_ctx(0xCE4374F6u, "cellGamePatchCheck",          hle_venide_cellGamePatchCheck);
    ps3_hle_register_ctx(0xDB9819F3u, "cellGameDataCheck",           hle_venide_cellGameDataCheck);
    ps3_hle_register_ctx(0x70ACEC67u, "cellGameContentPermit",       hle_venide_cellGameContentPermit);
    ps3_hle_register_ctx(0x1DFBFDD6u, "cellSaveDataListLoad2",       hle_venide_cellSaveDataListLoad2);
    ps3_hle_register_ctx(0xFBD5C856u, "cellSaveDataAutoLoad2",       hle_venide_cellSaveDataAutoLoad2);
    ps3_hle_register_ctx(0x011EE38Bu, "_cellSpursLFQueueInitialize", hle_venide_cellSpursLFQueueInitialize);
    ps3_hle_register_ctx(0x8A85674Du, "_cellSpursLFQueuePushBody",   hle_venide_cellSpursLFQueuePushBody);

    /* Leak-free cellSpursEventFlag pool (512 slots + recycle on DetachLv2EventQueue) */
    ps3_hle_register_ctx(0xAF671595u, "cellSpursEventFlagInitialize",          hle_venide_cellSpursEventFlagInitialize);
    ps3_hle_register_ctx(0x5EF96465u, "_cellSpursEventFlagInitialize",         hle_venide_cellSpursEventFlagInitializeInternal);
    ps3_hle_register_ctx(0x87630976u, "cellSpursEventFlagAttachLv2EventQueue", hle_venide_cellSpursEventFlagAttachLv2EventQueue);
    ps3_hle_register_ctx(0x22AAB31Du, "cellSpursEventFlagDetachLv2EventQueue", hle_venide_cellSpursEventFlagDetachLv2EventQueue);
    ps3_hle_register_ctx(0xF5507729u, "cellSpursEventFlagSet",                 hle_venide_cellSpursEventFlagSet);
    ps3_hle_register_ctx(0x373523D4u, "cellSpursEventFlagWait",                hle_venide_cellSpursEventFlagWait);
    ps3_hle_register_ctx(0x6D2D9339u, "cellSpursEventFlagTryWait",             hle_venide_cellSpursEventFlagTryWait);
    ps3_hle_register_ctx(0x4AC7BAE4u, "cellSpursEventFlagClear",               hle_venide_cellSpursEventFlagClear);

    /* cellSail lifecycle + Future + adapters */
    ps3_hle_register_ctx(0x23654375u, "cellSailPlayerInitialize2",           hle_venide_cellSailPlayerInitialize2);
    ps3_hle_register_ctx(0x18B4629Du, "cellSailPlayerFinalize",              hle_venide_cellSailPlayerFinalize);
    ps3_hle_register_ctx(0xD7938B8Du, "cellSailPlayerCreateDescriptor",      hle_venide_cellSailPlayerCreateDescriptor);
    ps3_hle_register_ctx(0xFC839BD4u, "cellSailPlayerDestroyDescriptor",     hle_venide_cellSailPlayerDestroyDescriptor);
    ps3_hle_register_ctx(0x7C8DFF3Bu, "cellSailPlayerAddDescriptor",         hle_venide_cellSailPlayerAddDescriptor);
    ps3_hle_register_ctx(0xD5F9A15Bu, "cellSailDescriptorGetStreamType",     hle_venide_cellSailDescriptorGetStreamType);
    ps3_hle_register_ctx(0x0ABB318Bu, "cellSailDescriptorCreateDatabase",    hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x28336E89u, "cellSailDescriptorDestroyDatabase",   hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x76B1A425u, "cellSailDescriptorSetAutoSelection",  hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x47632810u, "cellSailPlayerReplaceEventHandler",   hle_venide_cellSailPlayerReplaceEventHandler);
    ps3_hle_register_ctx(0xBDF21B0Fu, "cellSailPlayerBoot",                  hle_venide_cellSailPlayerBoot);
    ps3_hle_register_ctx(0x34ECC1B9u, "cellSailPlayerOpenStream",            hle_venide_cellSailPlayerOpenStream);
    ps3_hle_register_ctx(0x85BEFFCCu, "cellSailPlayerCloseStream",           hle_venide_cellSailPlayerCloseStream);
    ps3_hle_register_ctx(0x477501F6u, "cellSailPlayerOpenEsVideo",           hle_venide_cellSailPlayerOpenEsVideo);
    ps3_hle_register_ctx(0x145F9B11u, "cellSailPlayerOpenEsAudio",           hle_venide_cellSailPlayerOpenEsAudio);
    ps3_hle_register_ctx(0xE535B0D3u, "cellSailPlayerStart",                 hle_venide_cellSailPlayerStart);
    ps3_hle_register_ctx(0xEBA8D4ECu, "cellSailPlayerStop",                  hle_venide_cellSailPlayerStop);
    ps3_hle_register_ctx(0xFC5BAF8Au, "cellSailPlayerSetRepeatMode",         hle_venide_cellSailPlayerSetRepeatMode);
    ps3_hle_register_ctx(0x5F7C7A6Fu, "cellSailPlayerSetParameter",          hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x1139A206u, "cellSailPlayerSetSoundAdapter",       hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x18BCD21Bu, "cellSailPlayerSetGraphicsAdapter",    hle_venide_cellSailPlayerSetGraphicsAdapter);
    ps3_hle_register_ctx(0xD1D55A90u, "cellSailPlayerSetPaused",             hle_venide_cellSailPlayerSetPaused);
    ps3_hle_register_ctx(0x1C983864u, "cellSailGraphicsAdapterInitialize",   hle_venide_cellSailGraphicsAdapterInitialize);
    ps3_hle_register_ctx(0x69793952u, "cellSailPlayerUnsubscribeEvent",      hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x4CC54F8Eu, "cellSailFutureInitialize",            hle_venide_cellSailFutureInitialize);
    ps3_hle_register_ctx(0x9553AF65u, "cellSailFutureFinalize",              hle_venide_cellSailOk);
    ps3_hle_register_ctx(0xA37FED15u, "cellSailFutureSet",                   hle_venide_cellSailFutureSet);
    ps3_hle_register_ctx(0x3A2D806Cu, "cellSailFutureGet",                   hle_venide_cellSailFutureGet);
    ps3_hle_register_ctx(0x0247C69Eu, "cellSailGraphicsAdapterGetFrame",     hle_venide_cellSailGraphicsAdapterGetFrame);
    ps3_hle_register_ctx(0x44A20E79u, "cellSailGraphicsAdapterUpdateAvSync", hle_venide_cellSailOk);
    ps3_hle_register_ctx(0xFFD58AA4u, "cellSailGraphicsAdapterGetFormat",    hle_venide_cellSailGraphicsAdapterGetFormat);
    ps3_hle_register_ctx(0x1872331Bu, "cellSailGraphicsAdapterPtsToTimePosition", hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x76488BB1u, "cellSailGraphicsAdapterFinalize",     hle_venide_cellSailGraphicsAdapterFinalize);
    ps3_hle_register_ctx(0x7EB8D6B5u, "cellSailSoundAdapterGetFrame",        hle_venide_cellSailSoundAdapterGetFrame);
    ps3_hle_register_ctx(0xEEC22809u, "cellSailSoundAdapterUpdateAvSync",    hle_venide_cellSailOk);
    ps3_hle_register_ctx(0xF25F197Du, "cellSailSoundAdapterGetFormat",       hle_venide_cellSailOk);
    ps3_hle_register_ctx(0xD1462438u, "cellSailSoundAdapterFinalize",        hle_venide_cellSailOk);

    /* cellPamfReader overrides for cellSailDescriptorCreateDatabase */
    ps3_hle_register_ctx(0xD0230671u, "cellPamfReaderGetNumberOfSpecificStreams", hle_venide_cellPamfReaderGetNumberOfSpecificStreams);
    ps3_hle_register_ctx(0x28B4E2C1u, "cellPamfReaderSetStreamWithTypeAndIndex",  hle_venide_cellSailOk);
    ps3_hle_register_ctx(0x9AB20793u, "cellPamfReaderGetStreamTypeAndChannel",    hle_venide_cellPamfReaderGetStreamTypeAndChannel);
    ps3_hle_register_ctx(0x67FD273Bu, "cellPamfReaderGetStreamInfo",              hle_venide_cellPamfReaderGetStreamInfo);

    /* cellOskDialog: native keyboard typing with sysutil lifecycle events */
    ps3_hle_register_ctx(0x7FCFC915u, "cellOskDialogLoadAsync",                   hle_venide_cellOskDialogLoadAsync);
    ps3_hle_register_ctx(0x3D1E1931u, "cellOskDialogUnloadAsync",                 hle_venide_cellOskDialogUnloadAsync);
    ps3_hle_register_ctx(0xB6D84526u, "cellOskDialogAbort",                       hle_venide_cellOskDialogAbort);
    ps3_hle_register_ctx(0x7F21C918u, "cellOskDialogAddSupportLanguage",          hle_venide_cellOskDialogOk);

    /* cellSpursJq (AppJobQueue + EdgeGeometry_JobQueue) */
    ps3_hle_register_ctx(0x43DDAB4Fu, "cellSpursJobQueueAttributeInitialize",                hle_venide_jq_ok);
    ps3_hle_register_ctx(0x0F03F712u, "cellSpursJobQueueAttributeSetSubmitWithEntryLock",    hle_venide_jq_ok);
    ps3_hle_register_ctx(0xF244E799u, "_cellSpursCreateJobQueue",                            hle_venide_jq_create);
    ps3_hle_register_ctx(0x983BE7FCu, "_cellSpursCreateJobQueueWithJobDescriptorPool",       hle_venide_jq_ok);
    ps3_hle_register_ctx(0x8C97A96Cu, "cellSpursShutdownJobQueue",                           hle_venide_jq_ok);
    ps3_hle_register_ctx(0x8CE4CFFAu, "cellSpursJoinJobQueue",                               hle_venide_jq_ok);
    ps3_hle_register_ctx(0xF5DE6363u, "cellSpursJobQueuePortInitializeWithDescriptorBuffer", hle_venide_jq_port_init_desc);
    ps3_hle_register_ctx(0x26FA81B4u, "cellSpursJobQueuePortFinalize",                       hle_venide_jq_ok);
    ps3_hle_register_ctx(0xF11FE0F1u, "cellSpursJobQueuePort2Create",                        hle_venide_jq_ok);
    ps3_hle_register_ctx(0xC485D207u, "cellSpursJobQueuePort2Destroy",                       hle_venide_jq_ok);
    ps3_hle_register_ctx(0xC39173A4u, "_cellSpursJobQueuePort2CopyPushJobBody",              hle_venide_jq_copy_push_job);
    ps3_hle_register_ctx(0xB53436E7u, "_cellSpursJobQueuePort2PushJobListBody",              hle_venide_jq_push_job_list);
    ps3_hle_register_ctx(0xFACB3CEDu, "cellSpursJobQueuePort2Sync",                          hle_venide_jq_port2_sync);

    /* Mouse & Keyboard input (cellPad merge + cellKbRead) */
    ps3_hle_register_ctx(0x8B72CDA1u, "cellPadGetData",                                      hle_venide_cellPadGetData);
    ps3_hle_register_ctx(0xFF0A21B7u, "cellKbRead",                                          hle_venide_cellKbRead);

    std::printf("[venide] shared HLE overrides registered\n");
}
