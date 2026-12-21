/*
 * Armored Core: Verdict Day (BLUS31194) per-game descriptor, hooks, and overrides.
 */
#include "venide_game_info.h"

#include <cstdio>

static void acvd_register_hooks(void)
{
    /*
     * ACVD-specific HLE / runtime delta over ACV:
     *   - cellHttp / cellHttpUtil / cellSsl (regulation CDN fetch)
     *   - cellMsgDialogOpenErrorCode (0x3E22CB4B)
     *   - sys_net_abort_socket (0x8D1B77FB)
     *   - BLUS31194_DLC add-on mount & BLUS30516_00 save transfer
     *   - Native mouse camera hooks (AcCameraAngleCtrl / AcMoveController /
     *     SnipeCameraAngleCtrl, mirroring port/acv/acv_hooks.cpp) once
     *     BLUS31194 Update 01.02 addresses are lifted.
     *
     * Arbitrary frame-rate & logic decoupling parity blueprint (mirror
     * port/acv/acv_hooks.cpp once BLUS31194 Update 01.02 EBOOT.elf is lifted):
     *   1. Locate Dantelion2 DLDefaultFlipController_Ps3Gcm vtable (same
     *      CELL_GCM_DISPLAY_HSYNC_WITH_NOISE mode = 5 switch as ACV) and hook:
     *        - Initialize()   -> force flip mode 5 when VENIDE_FPS_LIMIT != native
     *        - SetFlipMode()  -> override 30/60 Hz modes (0..2) -> mode 5
     *        - WaitVBlank()   -> steady_clock hybrid sleep+yield cap for
     *                            cellGcmGetFlipPeriodNs(), or immediate return
     *                            when uncapped (period == 0)
     *   2. Hook WorldImpl::Update(dt) to clamp dt to [1e-4f, 0.1f] and check
     *      whether ACVD retains ACV's 4 framerate-coupled constant-pool slots
     *      (0.01f / 0.03f over-speed decay, 0.80f per-frame decay, 1/60f lean
     *      step) and the 5-frame App->frame_count (+0x4) grace window.
     */
    std::printf("[acvd] BLUS31194 hooks registered\n");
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
