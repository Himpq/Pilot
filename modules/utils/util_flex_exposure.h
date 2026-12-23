/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 *
 * ---------------------------------------------------------------------------
 * LICENSE NOTE FOR REVIEWERS — see util_flex_exposure.c for the full text.
 *
 * This file is GPL-3.0-only (offsets derive from three GPL-3.0 projects) while
 * the rest of modules/utils/ is MIT. GPL-3.0 cannot be combined into an MIT
 * work, so the original SPDX identifier is deliberately preserved and the
 * decision is left to upstream. Nothing here is claimed to be MIT.
 * ---------------------------------------------------------------------------
 */
#ifndef PILOT_UTIL_FLEX_EXPOSURE_H
#define PILOT_UTIL_FLEX_EXPOSURE_H

#include "pilot.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Number of patch sites. Shared with the host unit test. */
#define FLEX_RO_SITE_COUNT   43u
#define FLEX_MENU_SITE_COUNT 13u
#define FLEX_PID_COUNT       4u
#define FLEX_OPT_SITE_COUNT  30u
#define FLEX_PAIR_COUNT      16u

/* Sanity ceiling for a prohibition counter. A live counter is a small
 * reference count; anything above this means the offset does not point at
 * the structure we expect and the patch must refuse to run. */
#define FLEX_COUNTER_MAX     4096u

typedef enum {
    PILOT_FLEX_STATE_ORIGINAL   = 0,
    PILOT_FLEX_STATE_APPLIED    = 1,
    PILOT_FLEX_STATE_PREPATCHED = 2,
    PILOT_FLEX_STATE_CONFLICT   = 3,
    PILOT_FLEX_STATE_UNAVAIL    = 4
} PilotFlexState;

/* One prohibition counter / availability flag pair, plus the descriptor slot
 * that must hold the relocated flag address. */
typedef struct FlexPairSite {
    uint32_t pid;
    uint64_t counter_off;
    uint64_t flag_off;
    uint64_t slot_off;
} FlexPairSite;

/* One video custom key option (nested unordered_map<pid, unordered_map<enum, u8>>). */
typedef struct FlexOptSite {
    uint32_t pid;
    uint32_t enum_val;
} FlexOptSite;

/* Offset tables are exported so the host test can assert them against the
 * stock appFw.so image without linking the camera runtime. */
const FlexPairSite *flex_exposure_pair_sites(void);
const FlexOptSite *flex_exposure_opt_sites(void);
uint64_t flex_exposure_menu_site(uint32_t index);
uint32_t flex_exposure_ro_guard_pid(uint32_t index);
uint64_t flex_exposure_ro_site(uint32_t index);
uint32_t flex_exposure_pid(uint32_t index);
uint64_t flex_exposure_support_map_off(void);
uint64_t flex_exposure_option_map_off(void);
uint64_t flex_exposure_option_map2_off(void);

PilotFlexState flex_exposure_status(const PilotApi *api, char *detail, size_t detail_cap);
int flex_exposure_apply(const PilotApi *api, char *detail, size_t detail_cap);
int flex_exposure_revert(const PilotApi *api, char *detail, size_t detail_cap);

/* PilotUtils sub-tool descriptor.
 *
 * The apply / revert / status signatures already match PilotUtilTool's
 * function-pointer types exactly, so the descriptor below needs no adapter.
 * The only thing that needs care is the state enum: PilotFlexState and
 * PilotUtilState happen to use the same numeric values today, and
 * flex_exposure_tool_state() converts explicitly rather than relying on that,
 * with a compile-time check that the mapping stays in sync.
 *
 * Declared here rather than in pilot_utils.h to keep this file's GPL-3.0
 * boundary explicit. */
struct PilotUtilTool;
extern const struct PilotUtilTool g_util_flex_exposure;

#ifdef __cplusplus
}
#endif

#endif /* PILOT_UTIL_FLEX_EXPOSURE_H */
