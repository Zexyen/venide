#pragma once
/*
 * Per-game metadata and hook registration interface implemented once per
 * target (port/acv/acv_hooks.cpp and port/acvd/acvd_hooks.cpp) and consumed
 * by the shared runner (port/common/venide_runner.cpp).
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VenideGameInfo {
    const char* id;            /* "acv" or "acvd" */
    const char* title;         /* Display / window title */
    const char* title_id;      /* "BLUS30516" or "BLUS31194" */
    const char* np_comm_id;    /* "NPWR03050_00" or "NPWR04749_00" */
    void (*register_hooks)(void);
    void (*load_prx_modules)(void);
} VenideGameInfo;

const VenideGameInfo* venide_game_info(void);

#ifdef __cplusplus
}
#endif
