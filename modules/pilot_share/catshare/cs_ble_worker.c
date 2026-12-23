/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#define _GNU_SOURCE
#include "hardware/pilot_bluetooth.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define CS_MAX_PEERS 8

typedef struct {
    uint8_t addr[6];
    int8_t  rssi;
    uint8_t flag;
    char    name[32];
} CsPeerEntry;

typedef struct {
    uint32_t    count;
    CsPeerEntry peers[CS_MAX_PEERS];
    char        summary[192];
} CsScanReport;

typedef struct { char path[104]; int (*cb)(int, void *); } MgtOpen;
extern uint16_t BSA_MgtOpenInit(MgtOpen *), BSA_MgtOpen(MgtOpen *);
extern uint16_t BSA_MgtCloseInit(uint32_t *), BSA_MgtClose(uint32_t *);
extern uint16_t BSA_DiscStartInit(PilotBtDiscovery *), BSA_DiscStart(PilotBtDiscovery *);
extern uint16_t BSA_DiscAbortInit(uint32_t *), BSA_DiscAbort(uint32_t *);
_Static_assert(sizeof(MgtOpen) == 112 && sizeof(PilotBtDiscovery) == 40, "BSA FW 2.00");

static CsPeerEntry g_peers[CS_MAX_PEERS];
static int         g_peer_count;
static atomic_int  g_done, g_reports, g_matches;

static int cs_mgt_cb(int event, void *data)
{
    (void)event; (void)data;
    return 0;
}

static void cs_extract_name(const uint8_t *v, size_t len, char *out, size_t cap)
{
    /* Mutual Transfer Alliance 0x16 service data (len=29):
     * bytes 0..1: 16-bit UUID, bytes 2..11: header/device ID, bytes 12..28: UTF-8 name (tab/NUL padded). */
    size_t start = 12;
    if (len <= start) { out[0] = '\0'; return; }
    size_t n = len - start;
    if (n >= cap) n = cap - 1;
    size_t w = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t c = v[start + i];
        if (c == 0 || c == '\t') break;
        if (c >= 0x20 || c >= 0x80) out[w++] = (char)c;
    }
    while (w > 0 && out[w - 1] == ' ') --w;
    out[w] = '\0';
}

static void cs_disc_cb(int event, const unsigned char *p)
{
    if (event == 1) { g_done = 1; return; }
    if (event || !p) return;
    ++g_reports;
    static const unsigned char uuid[] = {
        0x89,0x67,0x45,0x23,0x81,0x00,0x00,0x80,0x00,0x10,0,0,0x31,0x33,0,0
    };
    PilotBtAds ads = pilot_bt_discovery_ads(p, 524);
    uint8_t type;
    const uint8_t *v;
    size_t len;
    int has_uuid = 0, flag = -1;
    char name[32] = {0};

    while (pilot_bt_next_ad(&ads, &type, &v, &len) > 0) {
        if ((type == 6 || type == 7) && len == 16 && !memcmp(v, uuid, 16))
            has_uuid = 1;
        else if (type == 0x16 && len == 8 && v[0] == 30)
            flag = v[1];
        else if (type == 0x16 && len == 29)
            cs_extract_name(v, len, name, sizeof(name));
    }
    if (!has_uuid || flag < 0) return;
    ++g_matches;

    for (int i = 0; i < g_peer_count; ++i) {
        if (!memcmp(g_peers[i].addr, p, 6)) {
            if (name[0] && !g_peers[i].name[0])
                snprintf(g_peers[i].name, sizeof(g_peers[i].name), "%s", name);
            g_peers[i].rssi = (int8_t)p[7];
            return;
        }
    }
    if (g_peer_count < CS_MAX_PEERS) {
        CsPeerEntry *e = &g_peers[g_peer_count++];
        memset(e, 0, sizeof(*e));
        memcpy(e->addr, p, 6);
        e->rssi = (int8_t)p[7];
        e->flag = (uint8_t)flag;
        if (name[0])
            snprintf(e->name, sizeof(e->name), "%s", name);
        else
            snprintf(e->name, sizeof(e->name), "Peer %02X:%02X", p[4], p[5]);
    }
}

__asm__(".text\n.global worker\nworker:\nldr x0,[sp]\nb scan_main");
void scan_main(long argc)
{
    (void)argc;
    alarm(10);
    MgtOpen m = {0};
    int open = BSA_MgtOpenInit(&m), start = -1, abort_rc = -1, close_rc = -1, ticks = 0;
    if (!open) {
        strcpy(m.path, "/tmp_bt/");
        m.cb = cs_mgt_cb;
        open = BSA_MgtOpen(&m);
    }
    if (!open) {
        PilotBtDiscovery d = {0};
        start = BSA_DiscStartInit(&d);
        if (!start) {
            pilot_bt_prepare_le_scan(&d, 3, cs_disc_cb);
            start = BSA_DiscStart(&d);
        }
        uint32_t req = 0;
        if (!start) {
            while (!g_done && ticks < 40) { usleep(100000); ++ticks; }
            if (!g_done) {
                abort_rc = BSA_DiscAbortInit(&req);
                if (!abort_rc) abort_rc = BSA_DiscAbort(&req);
                usleep(200000);
            }
        }
        close_rc = BSA_MgtCloseInit(&req);
        if (!close_rc) close_rc = BSA_MgtClose(&req);
    }
    CsScanReport rep;
    memset(&rep, 0, sizeof(rep));
    rep.count = (uint32_t)g_peer_count;
    for (int i = 0; i < g_peer_count; ++i)
        rep.peers[i] = g_peers[i];
    snprintf(rep.summary, sizeof(rep.summary),
             "open=%d start=%d ticks=%d done=%d reports=%d matches=%d peers=%d close=%d",
             open, start, ticks, (int)g_done, (int)g_reports, (int)g_matches,
             g_peer_count, close_rc);
    ssize_t w = write(3, &rep, sizeof(rep));
    _exit(w == (ssize_t)sizeof(rep) ? 0 : 1);
}
