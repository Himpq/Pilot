/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_TRIGGER_H
#define PILOT_SHARE_TRIGGER_H

#include "pilot_appfw_state.h"
#include "pilot_media_db.h"
#include "catshare/cs_sender.h"
#include "share_ui.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const PilotApi *g_ps_api;
static uintptr_t g_ps_appfw_base;
static PilotMediaDb g_ps_mdb;
static atomic_int g_ps_active, g_ps_sent_count;
static pthread_t g_ps_tid;
static const SigmaPbHost *host;

static pthread_mutex_t g_ps_stat_lock = PTHREAD_MUTEX_INITIALIZER;
static char            g_ps_stat[384] = "idle";
static uint64_t ps_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static uintptr_t ps_find_appfw_base(void)
{
    if (g_ps_appfw_base) return g_ps_appfw_base;
    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp) return 0;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        unsigned long long lo = 0, hi = 0, off = 0;
        char perms[8] = {0};
        if (sscanf(line, "%llx-%llx %7s %llx", &lo, &hi, perms, &off) == 4 &&
            off == 0 && perms[2] == 'x' && strstr(line, "appFw.so")) {
            g_ps_appfw_base = (uintptr_t)lo;
            break;
        }
    }
    fclose(fp);
    return g_ps_appfw_base;
}

static void ps_set_status(const char *s)
{
    pthread_mutex_lock(&g_ps_stat_lock);
    snprintf(g_ps_stat, sizeof(g_ps_stat), "%s", s ? s : "");
    pthread_mutex_unlock(&g_ps_stat_lock);
}

static void ps_get_status(char *out, size_t cap)
{
    uintptr_t base = ps_find_appfw_base();
    uint32_t sm = base ? pilot_appfw_read_sysmode(g_ps_api, base) : 0u;
    uint32_t cur = 0, play = 0;
    if (base) (void)pilot_appfw_read_playback_unique_id(g_ps_api, base, &cur, &play);
    pthread_mutex_lock(&g_ps_stat_lock);
    snprintf(out, cap, "active=%d ui=%d sent=%d sm=%u cur=0x%x play=0x%x %s",
             (int)g_ps_active, (int)atomic_load(&share.visible), (int)g_ps_sent_count,
             sm, cur, play, g_ps_stat);
    pthread_mutex_unlock(&g_ps_stat_lock);
}

static int ps_has_ext_ci(const char *path, const char *ext)
{
    size_t pl = strlen(path), el = strlen(ext);
    return pl >= el && strcasecmp(path + pl - el, ext) == 0;
}

static int ps_resolve_current_photo(char *path_out, size_t cap)
{
    uintptr_t base = ps_find_appfw_base();
    if (!base) return -1;
    if (!g_ps_mdb.ready && pilot_media_db_init(&g_ps_mdb, (uint64_t)base) != 0)
        return -2;
    uint32_t uid = pilot_appfw_read_playback_unique_id(g_ps_api, base, NULL, NULL);
    if (!uid) return -3;
    PilotMediaRecordPaths rec;
    int rc = pilot_media_db_select_paths(&g_ps_mdb, uid, &rec);
    if (rc != 0) return -4;

    const char *chosen = NULL;
    if (rec.primary[0] && (ps_has_ext_ci(rec.primary, ".JPG") || ps_has_ext_ci(rec.primary, ".JPEG") || ps_has_ext_ci(rec.primary, ".HIF")))
        chosen = rec.primary;
    else if (rec.secondary[0] && (ps_has_ext_ci(rec.secondary, ".JPG") || ps_has_ext_ci(rec.secondary, ".JPEG") || ps_has_ext_ci(rec.secondary, ".HIF")))
        chosen = rec.secondary;
    else if (rec.primary[0])
        chosen = rec.primary;
    else if (rec.secondary[0])
        chosen = rec.secondary;
    if (!chosen) return -5;
    snprintf(path_out, cap, "%s", chosen);
    return 0;
}

static void ps_on_transfer_progress(uint32_t sent, uint32_t total, const char *stage, void *user)
{
    (void)user;
    pthread_mutex_lock(&share.lock);
    share.sent = sent;
    share.total = total;
    if (stage) snprintf(share.stage, sizeof(share.stage), "%s", stage);
    share.changed = 1;
    pthread_mutex_unlock(&share.lock);
}

static void ps_scan(uint32_t uid)
{
    char path[264] = {0}, status[96];
    uint32_t len = 0;
    const char *step = "photo";
    int rc = ps_resolve_current_photo(path, sizeof(path));
    if (!rc && uid != pilot_appfw_read_playback_unique_id(g_ps_api, g_ps_appfw_base, NULL, NULL))
        rc = -6;
    if (!rc) {
        step = "file_size";
        rc = cs_query_file_size(path, &len);
    }
    pthread_mutex_lock(&share.lock);
    if (!rc) {
        snprintf(share.path, sizeof(share.path), "%s", path);
        share.total = len;
        share.changed = 1;
    }
    int canceled = !share.visible || uid != share.uid;
    pthread_mutex_unlock(&share.lock);
    CsPeerList list = {0};
    int scanning = !rc && !canceled;
    if (scanning) {
        step = "ble_scan";
        ps_set_status("scanning");
        rc = cs_discover_peers(&list);
    }
    snprintf(status, sizeof(status), "%s rc=%d peers=%u", canceled ? "canceled" : step, rc, (unsigned)list.count);
    if (g_ps_api->mlog && g_ps_api->mlog->print) {
        char log[128];
        snprintf(log, sizeof(log), "PILOT_SHARE %s", status);
        g_ps_api->mlog->print(g_ps_api->mlog, log);
    }
    ps_set_status(status);
    pthread_mutex_lock(&share.lock);
    share.failure = scanning ? PS_FAIL_DISCOVERY : PS_FAIL_PHOTO;
    share.peers = list;
    share.kind = rc ? SIGMA_PB_ERROR : SIGMA_PB_LIST;
    if (rc) snprintf(share.result, sizeof(share.result), "%s", status);
    share.changed = 1;
    pthread_mutex_unlock(&share.lock);
}

static void ps_send(void)
{
    char result[256] = {0}, status[384];
    ps_set_status("sending");
    uint64_t start = ps_now_ms();
    int rc = cs_send_file_to_peer(&share.target, share.path, ps_on_transfer_progress,
                                  NULL, result, sizeof(result));
    uint64_t elapsed = ps_now_ms() - start;
    if (!rc) ++g_ps_sent_count;
    snprintf(status, sizeof(status), "rc=%d %s session_ms=%llu", rc, result, (unsigned long long)elapsed);
    ps_set_status(status);
    if (g_ps_api && g_ps_api->mlog && g_ps_api->mlog->print) {
        char log[420];
        snprintf(log, sizeof(log), "PILOT_SHARE send %s", status);
        (void)g_ps_api->mlog->print(g_ps_api->mlog, log);
    }
    pthread_mutex_lock(&share.lock);
    share.failure = PS_FAIL_SEND;
    share.kind = rc ? SIGMA_PB_ERROR : SIGMA_PB_DONE;
    snprintf(share.result, sizeof(share.result), "%.159s", rc ? result : share.target.name);
    share.changed = 1;
    pthread_mutex_unlock(&share.lock);
}

static void *ps_worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&share.lock);
    while (g_ps_active) {
        while (g_ps_active && !share.job) pthread_cond_wait(&share.ready, &share.lock);
        if (!g_ps_active) break;
        int job = share.job;
        uint32_t uid = share.uid;
        share.job = 0;
        share.running = 1;
        pthread_mutex_unlock(&share.lock);
        if (job == PS_SCAN) ps_scan(uid);
        else ps_send();
        pthread_mutex_lock(&share.lock);
        share.running = 0;
        if (share.visible && share.uid != uid) ps_queue_scan();
    }
    pthread_mutex_unlock(&share.lock);
    return NULL;
}

static int ps_trigger_start(const PilotApi *api, char *out, size_t cap)
{
    if (g_ps_active) return 0;
    g_ps_api = api;
    host = sigma_pb_host();
    if (!api || !api->memory_read || !ps_find_appfw_base() || !host) {
        snprintf(out, cap, "err=%s", !host ? "sigma_playback_v1 missing" : "appfw unavailable");
        return -1;
    }
    g_ps_active = 1;
    int rc = pthread_create(&g_ps_tid, NULL, ps_worker, NULL);
    if (rc || host->add(&ps_tool)) {
        g_ps_active = 0;
        if (!rc) {
            pthread_mutex_lock(&share.lock);
            pthread_cond_signal(&share.ready);
            pthread_mutex_unlock(&share.lock);
            pthread_join(g_ps_tid, NULL);
        }
        snprintf(out, cap, "err=share registration worker=%d", rc);
        return -1;
    }
    ps_set_status("registered");
    snprintf(out, cap, "ok sigma_playback_v1");
    return 0;
}

static void ps_trigger_stop(void)
{
    if (!g_ps_active) return;
    host->remove(&ps_tool);
    pthread_mutex_lock(&share.lock);
    g_ps_active = 0;
    pthread_cond_signal(&share.ready);
    pthread_mutex_unlock(&share.lock);
    pthread_join(g_ps_tid, NULL);
    ps_set_status("stopped");
}
#endif
