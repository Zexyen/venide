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
