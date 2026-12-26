/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 */
#ifndef SDB_DEBUG_MOD_H
#define SDB_DEBUG_MOD_H

#include "pilot.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDB_DEBUG_MOD_ABI_VERSION 1u

#define SDB_MOD_INIT_SYMBOL   "sdb_mod_init"
#define SDB_MOD_CALL_SYMBOL   "sdb_mod_call"
#define SDB_MOD_DEINIT_SYMBOL "sdb_mod_deinit"
#define SDB_PROBE_MAIN_SYMBOL "sdb_probe_main"

typedef int (*SdbModInitFn)(const PilotApi *api, const char *arg, char *out, size_t out_cap);
typedef int (*SdbModCallFn)(const PilotApi *api, const char *arg, char *out, size_t out_cap);
typedef int (*SdbModDeinitFn)(const PilotApi *api, char *out, size_t out_cap);
typedef int (*SdbProbeMainFn)(const PilotApi *api, const char *arg, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* SDB_DEBUG_MOD_H */
