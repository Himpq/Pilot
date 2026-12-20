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

/* ---- Read-only body-state probe (diagnostic build) ------------------------
 *
 * Reads the values the stock firmware keeps for Log Shooting / Base ISO and
 * reports them in the log. It NEVER writes, never calls mprotect and never
 * touches a code page, so it is safe to run on any body regardless of the
 * toggle state.
 *
 * This exists to answer one question offline-impossible to answer: the values
 * live in .bss and are zero in the on-disk appFw.so, so the only way to learn
 * whether the persisted Log mode is readable at runtime is to ask the camera.
 *
 * `found` is 0 when a site could not be read at all (engine not initialised
 * yet, or the address is not mapped). Values are reported verbatim, including
 * out-of-range ones, because the whole point is to see what is really there. */
typedef struct CineProbe {
    int      found;         /* 1 = at least one site was read               */
    uint32_t log_mode;      /* PID 0x467 current value, if readable          */
    int      log_mode_ok;   /* 1 = log_mode was read                         */
    uint32_t base_iso;      /* 0x506 .bss record (0=800, 1=2500, 2=Auto)     */
    int      base_iso_ok;
    uint32_t step3[3];      /* HIGH Base ISO anchors, stock = 26             */
    int      step3_ok[3];
    uint32_t ei_rec[CINE_EI_REC_COUNT][2];
    int      ei_rec_ok[CINE_EI_REC_COUNT];
    /* Raw persist_unit window for PID 0x467 (Log Shooting). Dumped verbatim
     * because the field layout is not documented upstream; the current Log
     * Shooting selection is expected to be one of these words. */
    uint32_t persist[CINE_PERSIST_UNIT_LEN / 4u];
    int      persist_ok;
} CineProbe;

void cine_ei_probe(const PilotApi *api, CineProbe *out);

/* Read the persisted Log Shooting selection (0 Off, 1 Flexible ISO, 2 Cine EI
 * Quick, 3 Cine EI). Returns 1 on success. Read-only.
 *
 * Drives the fallback: the stock setter persists mode 2/3 to flash, so a body
 * can be sitting in Cine EI with the EI panel locked and the patch not applied.
 * Reading 2 or 3 here means the patch is needed regardless of the toggle. */
int cine_ei_read_log_mode(const PilotApi *api, uint32_t *mode_out);

#ifdef __cplusplus
}
#endif

#endif /* PILOT_CINE_EI_H */
