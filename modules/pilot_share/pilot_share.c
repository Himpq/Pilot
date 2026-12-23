/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#define _GNU_SOURCE
#include "pilot_mod_util.h"
#include "sdb_debug_mod.h"
#include "share_trigger.h"

PILOT_MODULE_META("pilot_share", "0.3.8", "catshare=1 ui=sigma_playback_v1 vht=1 mchan=10 bss=1");

#define PS_API __attribute__((visibility("default")))

/* Official Pilot boot-time module entrypoint */
PS_API PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof(PilotApi)) || api->abi_version != PILOT_ABI_VERSION)
        return PILOT_STATUS_INVALID_ARGUMENT;
    char msg[128] = {0};
    int rc = ps_trigger_start(api, msg, sizeof(msg));
    if (api->mlog && api->mlog->print) {
        char log[192];
        snprintf(log, sizeof(log), "PILOT_SHARE init rc=%d %s", rc, msg);
        (void)api->mlog->print(api->mlog, log);
    }
    return rc == 0 ? PILOT_STATUS_OK : PILOT_STATUS_SYSTEM;
}

/* SDB hot-load debug entrypoints (MOD LOAD / CALL / UNLOAD) */
PS_API int sdb_mod_init(const PilotApi *api, const char *arg, char *out, size_t cap)
{
    (void)arg;
    return ps_trigger_start(api, out, cap) == 0 ? 0 : -1;
}

PS_API int sdb_mod_call(const PilotApi *api, const char *arg, char *out, size_t cap)
{
    (void)api;
    if (!arg || !*arg || strcmp(arg, "status") == 0) {
        ps_get_status(out, cap);
        return 0;
    }
    if (strcmp(arg, "pb") == 0) {
        char path[264] = {0};
        int rc = ps_resolve_current_photo(path, sizeof(path));
        snprintf(out, cap, "rc=%d path=%s", rc, path);
        return 0;
    }
    if (strcmp(arg, "send") == 0) {
        char path[264] = {0};
        int rc = ps_resolve_current_photo(path, sizeof(path));
        if (rc != 0) {
            snprintf(out, cap, "pb_resolve_err=%d", rc);
            return 0;
        }
        (void)cs_send_file(path, out, cap);
        return 0;
    }
    if (strcmp(arg, "ui") == 0) {
        int rc = host->toggle(&ps_tool);
        snprintf(out, cap, "ui_toggle=%d", rc);
        return 0;
    }
    if (strcmp(arg, "scan") == 0) {
        CsPeerList list;
        int rc = cs_discover_peers(&list);
        size_t pos = (size_t)snprintf(out, cap, "rc=%d count=%u %s", rc, (unsigned)list.count, list.summary);
        for (uint32_t i = 0; i < list.count && pos + 64 < cap; ++i) {
            pos += (size_t)snprintf(out + pos, cap - pos, " | %u:%s(%02X:%02X,f=0x%x,r=%d)",
                                    (unsigned)i, list.peers[i].name,
                                    list.peers[i].addr[4], list.peers[i].addr[5],
                                    (unsigned)list.peers[i].flag, (int)list.peers[i].rssi);
        }
        return 0;
    }
    return -1;
}

PS_API int sdb_mod_deinit(const PilotApi *api, char *out, size_t cap)
{
    (void)api;
    ps_trigger_stop();
    snprintf(out, cap, "stopped=1");
    return 0;
}
