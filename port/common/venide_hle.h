#pragma once
/*
 * Shared Venide HLE overrides and missing-NID registrations common to both
 * Armored Core V (BLUS30516) and Armored Core: Verdict Day (BLUS31194).
 */
#ifdef __cplusplus
extern "C" {
#endif

void venide_hle_register_common(void);

#ifdef __cplusplus
}
#endif
