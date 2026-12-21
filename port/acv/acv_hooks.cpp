/*
 * Armored Core V (BLUS30516) per-game descriptor, hooks, and overrides.
 */
#include "venide_game_info.h"

#include <cstdio>

static void acv_register_hooks(void)
{
    std::printf("[acv] BLUS30516 hooks registered\n");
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
