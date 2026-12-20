/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Cine EI / Cine EI Quick research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/xyzhangxin/sony-a6700-powerful     (GPL-3.0-only)
 *       upstream a6700-2.00.json, the original offset source
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *   - https://github.com/Mehanna98/sony-a6700-open-gate      (GPL-3.0)
 */
#ifndef PILOT_CINE_EI_H
#define PILOT_CINE_EI_H

#include <stddef.h>
#include <stdint.h>

#include "pilot.h"
#include "pilot_cine_ei_offsets.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Counter sanity ceiling. A prohibition counter is a small boot-time tally; a
 * value above this means we are not looking at the structure we think we are. */
#define CINE_COUNTER_MAX 4096u

typedef enum {
    PILOT_CINE_STATE_ORIGINAL   = 0, /* every site stock                      */
    PILOT_CINE_STATE_APPLIED    = 1, /* applied by this module                */
    PILOT_CINE_STATE_PREPATCHED = 2, /* already unlocked by something else    */
    PILOT_CINE_STATE_CONFLICT   = 3, /* foreign bytes: refuse to touch        */
    PILOT_CINE_STATE_UNAVAIL    = 4  /* appFw not mapped / maps not ready     */
} PilotCineState;

/* Read-only inspection. Never writes. `detail` receives a short diagnostic
 * token intended for the log, not for the user menu. */
PilotCineState cine_ei_status(const PilotApi *api, char *detail, size_t detail_cap);

/* All-or-nothing unlock. Returns 1 on success (including "already applied").
 * On any failure every byte written so far is rolled back and the body is left
 * exactly as it was found. */
int cine_ei_apply(const PilotApi *api, char *detail, size_t detail_cap);

/* Restore every byte this module wrote. Returns 1 when the RAM side is stock.
 *
 * IMPORTANT: this cannot undo the flash write the stock set_log_shooting()
 * setter performs once the user selects Cine EI in the camera menu. The caller
 * must tell the user to switch Log Shooting back to Off / Flexible ISO *before*
 * disabling, otherwise the body boots into Cine EI with a locked EI panel. */
int cine_ei_revert(const PilotApi *api, char *detail, size_t detail_cap);

/* Offset table accessors, used by the host unit test to assert that the
 * generated table still matches the upstream specification. */
const CineBytePatch *cine_ei_byte_patches(void);
const CinePairSite  *cine_ei_pair_sites(void);
uint64_t cine_ei_support_map_off(void);

#ifdef __cplusplus
}
#endif

#endif /* PILOT_CINE_EI_H */
