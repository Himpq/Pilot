/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_UTILS_H
#define PILOT_UTILS_H

#include "pilot.h"
#include "pilot_ap_hook.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PILOT_UTIL_STATE_ORIGINAL   = 0,
    PILOT_UTIL_STATE_APPLIED    = 1,
    PILOT_UTIL_STATE_PREPATCHED = 2,
    PILOT_UTIL_STATE_CONFLICT   = 3,
    PILOT_UTIL_STATE_UNAVAIL    = 4
} PilotUtilState;

typedef struct PilotUtilTool {
    const char *id;
    int (*apply)(const PilotApi *api, char *detail, size_t detail_cap);
    int (*revert)(const PilotApi *api, char *detail, size_t detail_cap);
    PilotUtilState (*status)(const PilotApi *api, char *detail, size_t detail_cap);
} PilotUtilTool;

/* Sub-tool descriptors */
extern const PilotUtilTool g_util_sd_speed;
extern const PilotUtilTool g_util_shutter_off;
extern const PilotUtilTool g_util_fl23;
extern const PilotUtilTool g_util_cine_ei;
extern const PilotUtilTool g_util_ftp;
int util_cine_ei_post_boot_refresh(const PilotApi *api);
/* Flexible Exposure lives in util_flex_exposure.{c,h} (GPL-3.0-only, see the
 * license note in that file). Its descriptor is declared there rather than
 * here, to keep the GPL boundary explicit; pilot_utils.c includes that
 * header to reach it. */
extern const PilotUtilTool g_util_flex_exposure;

/* Native Creative Look short labels shared by FL23 and Fn setup. */
#define FL23_RID_C5_SHORT  0x020006BFu
#define FL23_RID_C6_SHORT  0x020006C0u

void fl23_init_presets(const PilotApi *api);
size_t fl23_get_choice_count(void);
const char *const *fl23_get_choice_labels(void);
int fl23_set_slots(const PilotApi *api, int c5_idx, int c6_idx, char *detail, size_t cap);
typedef struct {
    int changed5, changed6;
    uint32_t mode, slot, ids[2];
} Fl23Color;
typedef enum {
    FL23_SENT, FL23_BUSY, FL23_INACTIVE, FL23_FW_MISMATCH, FL23_NO_MAPPING
} Fl23Request;
Fl23Request fl23_send_color(Fl23Color *color, int target);
void fl23_refresh_lv(const PilotApi *api);
int fl23_on_suspend_park_ap(void);
int fl23_resume_reapply(const PilotApi *api, int c5_idx, int c6_idx,
                        int already_settled,
                        char *detail, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* PILOT_UTILS_H */
