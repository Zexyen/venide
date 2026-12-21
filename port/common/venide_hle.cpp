/*
 * Shared Venide HLE overrides for Dantelion2 (Armored Core V & Verdict Day).
 *
 * Registered BEFORE ppu_sysprx_register() so context-aware overrides take
 * precedence in ps3recomp's first-match-wins ctx table.
 */
#include "venide_hle.h"

#define PPU_NO_INLINE_LOADS
#include "ppu_recomp.h"

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sys/stat.h>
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
void spu_taskset_signal_task(uint32_t taskset_ea, uint32_t taskId);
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
    std::memset(vm_base + queue_ea, 0, 128);
    vm_write32(queue_ea + 0x10u, size);
    vm_write32(queue_ea + 0x14u, depth);
    vm_write64(queue_ea + 0x18u, (uint64_t)buffer_ea);
    vm_write32(queue_ea + 0x24u, direction);
    vm_write64(queue_ea + 0x70u, (uint64_t)owner_ea);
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
        uint16_t m_pop2 = vm_read16(q + 0x00u);
        uint16_t m_push = vm_read16(q + 0x08u);
        uint32_t used = (m_push >= m_pop2) ? (uint32_t)(m_push - m_pop2)
                                           : (uint32_t)(m_push + mod2 - m_pop2);
        if (used >= depth) {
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
        vm_write16(q + 0x08u, next_push);
        vm_write16(q + 0x0Eu, next_push);

        /* Pop one waiting SPU task from the +0x30 waiter ring if any. */
        uint16_t pack  = vm_read16(q + 0x30u);
        uint16_t tail  = (uint16_t)(pack & 31u);
        uint16_t head2 = (uint16_t)((pack >> 5) & 31u);
        uint16_t head  = (uint16_t)((pack >> 10) & 31u);
        if (head != tail) {
            uint32_t off = (head <= 14u) ? (0x32u + head * 2u)
                                         : (0x32u + (head - 15u) * 2u);
            uint16_t tid_val = vm_read16(q + off);
            uint16_t next_head = (uint16_t)((head + 1u) % 30u);
            uint16_t new_pack = (uint16_t)((next_head << 10) | (head2 << 5) | tail);
            vm_write16(q + 0x30u, new_pack);
            woke_task = (int)tid_val;
        }
        __sync_synchronize();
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

extern "C" void venide_hle_register_common(void)
{
    ps3_hle_register_ctx(0x15BAE46Bu, "_cellGcmInitBody",            hle_venide_cellGcmInitBody);
    ps3_hle_register_ctx(0xF52639EAu, "cellGameBootCheck",           hle_venide_cellGameBootCheck);
    ps3_hle_register_ctx(0xCE4374F6u, "cellGamePatchCheck",          hle_venide_cellGamePatchCheck);
    ps3_hle_register_ctx(0xDB9819F3u, "cellGameDataCheck",           hle_venide_cellGameDataCheck);
    ps3_hle_register_ctx(0x70ACEC67u, "cellGameContentPermit",       hle_venide_cellGameContentPermit);
    ps3_hle_register_ctx(0x1DFBFDD6u, "cellSaveDataListLoad2",       hle_venide_cellSaveDataListLoad2);
    ps3_hle_register_ctx(0x011EE38Bu, "_cellSpursLFQueueInitialize", hle_venide_cellSpursLFQueueInitialize);
    ps3_hle_register_ctx(0x8A85674Du, "_cellSpursLFQueuePushBody",   hle_venide_cellSpursLFQueuePushBody);
    std::printf("[venide] shared HLE overrides registered\n");
}
