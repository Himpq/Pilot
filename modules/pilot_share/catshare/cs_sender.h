/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_CS_SENDER_H
#define PILOT_SHARE_CS_SENDER_H

#include "hardware/pilot_bt_gatt.h"
#include "cs_crypto.h"
#include "cs_discover.h"
#include "cs_p2p.h"
#include "cs_transfer.h"
#include <pthread.h>

static inline int cs_query_file_size(const char *fsys_path, uint32_t *out_len)
{
    if (!fsys_path || !fsys_path[0]) return -1;
    uint8_t *buf = (uint8_t *)calloc(1, 3112);
    if (!buf) return -2;
    int rc = Fsys_FindFirst(fsys_path, 32, buf);
    uint64_t sz = 0;
    if (rc == 0) memcpy(&sz, buf + 8, 8);
    free(buf);
    if (rc != 0 || sz == 0 || sz > 64u * 1024u * 1024u) return -3;
    *out_len = (uint32_t)sz;
    return 0;
}

typedef struct {
    CsSession sess;
    int       tls_rc;
} CsTlsPrep;

static void *cs_tls_prep_thread(void *arg)
{
    CsTlsPrep *p = (CsTlsPrep *)arg;
    p->tls_rc = cs_session_init(&p->sess);
    return NULL;
}

static inline int cs_send_file_to_peer(const CsPeer *peer, const char *fsys_path,
                                       CsProgressFn on_progress, void *progress_user,
                                       char *out, size_t cap)
{
    if (!peer) return -1;
    uint32_t flen = 0;
    if (cs_query_file_size(fsys_path, &flen) != 0) {
        if (out) snprintf(out, cap, "err=file_stat path=%s", fsys_path ? fsys_path : "");
        return -1;
    }

    /* Pure CPU TLS cert generation runs in parallel with BLE; P2P stays serial to avoid BCM4339 radio collision */
    CsTlsPrep tls;
    memset(&tls, 0, sizeof(tls));
    tls.tls_rc = -1;
    pthread_t tls_tid;
    int tls_started = (pthread_create(&tls_tid, NULL, cs_tls_prep_thread, &tls) == 0);

    if (on_progress) on_progress(0, flen, "Connecting BLE...", progress_user);
    uint64_t t_bo0 = cs_time_us();
    int ble_retried = 0;
    PilotBtGatt gatt;
    int rc = pilot_bt_gatt_open(&gatt, peer->addr, 0xfa71u);
    if (rc == -ETIMEDOUT) {
        ble_retried = 1;
        pilot_bt_gatt_close(&gatt);
        usleep(200000);
        if (on_progress) on_progress(0, flen, "Retrying BLE...", progress_user);
        rc = pilot_bt_gatt_open(&gatt, peer->addr, 0xfa71u);
    }
    unsigned bo_ms = (unsigned)((cs_time_us() - t_bo0) / 1000u);
    if (rc != 0) {
        int lo = gatt.last_opened, lc = gatt.last_closed, ls = gatt.last_search;
        pilot_bt_gatt_close(&gatt);
        if (tls_started) { pthread_join(tls_tid, NULL); if (tls.tls_rc == 0) cs_session_free(&tls.sess); }
        if (out) snprintf(out, cap, "err=ble_open(%d o=%d c=%d s=%d bo=%u)", rc, lo, lc, ls, bo_ms);
        return -3;
    }

    rc = pilot_bt_gatt_set_mtu(&gatt, 0x9955u, 0x9953u, 512u);
    if (rc) {
        if (out) snprintf(out, cap, "BLE MTU (%d)", rc);
        pilot_bt_gatt_close(&gatt);
        if (tls_started) { pthread_join(tls_tid, NULL); if (tls.tls_rc == 0) cs_session_free(&tls.sess); }
        return -4;
    }

    uint8_t status_json[769];
    size_t slen = 0;
    memset(status_json, 0, sizeof(status_json));
    rc = pilot_bt_gatt_read_long(&gatt, 0x9955u, 0x9954u, status_json, sizeof(status_json) - 1, &slen);
    if (rc == -ETIMEDOUT && !g_pbt_closed) {
        memset(status_json, 0, sizeof(status_json));
        rc = pilot_bt_gatt_read_long(&gatt, 0x9955u, 0x9954u, status_json, sizeof(status_json) - 1, &slen);
    }
    char pubkey[160] = {0};
    if (rc != 0 || cs_parse_status_pubkey((const char *)status_json, pubkey, sizeof(pubkey)) != 0) {
        if (out) snprintf(out, cap, "BLE %s (%d) 9954 rc=%d len=%zu closed=%d",
                          rc && gatt.read_step ? gatt.read_step : "parse", gatt.read_status, rc, slen, (int)g_pbt_closed);
        pilot_bt_gatt_close(&gatt);
        if (tls_started) { pthread_join(tls_tid, NULL); if (tls.tls_rc == 0) cs_session_free(&tls.sess); }
        return -4;
    }

    if (tls_started) pthread_join(tls_tid, NULL);
    else (void)cs_tls_prep_thread(&tls);
    if (tls.tls_rc != 0) {
        pilot_bt_gatt_close(&gatt);
        if (out) snprintf(out, cap, "err=tls_init");
        return -5;
    }

    if (on_progress) on_progress(0, flen, "Starting Wi-Fi P2P...", progress_user);
    uint64_t t_pw0 = cs_time_us();
    CsP2pGroup p2p;
    rc = cs_p2p_start(&p2p);
    unsigned pw_ms = (unsigned)((cs_time_us() - t_pw0) / 1000u);
    if (rc != 0) {
        cs_session_free(&tls.sess);
        pilot_bt_gatt_close(&gatt);
        if (out) snprintf(out, cap, "err=p2p_start(%d)", rc);
        return -6;
    }

    char env[512] = {0};
    rc = cs_build_envelope(&tls.sess, pubkey, p2p.ssid, p2p.psk,
                           p2p.mac, p2p.port, env, sizeof(env));
    OPENSSL_cleanse(p2p.psk, sizeof(p2p.psk));
    if (rc != 0) {
        (void)cs_p2p_stop(&p2p);
        cs_session_free(&tls.sess);
        pilot_bt_gatt_close(&gatt);
        if (out) snprintf(out, cap, "err=envelope(%d)", rc);
        return -7;
    }

    rc = pilot_bt_gatt_write_long(&gatt, 0x9955u, 0x9953u, env, strlen(env));
    pilot_bt_gatt_close(&gatt);
    if (rc != 0) {
        (void)cs_p2p_stop(&p2p);
        cs_session_free(&tls.sess);
        if (out) snprintf(out, cap, "err=ble_write9953(%d)", rc);
        return -8;
    }

    if (on_progress) on_progress(0, flen, "Waiting for phone...", progress_user);
    CsTransfer xfer;
    memset(&xfer, 0, sizeof(xfer));
    xfer.session = &tls.sess;
    xfer.group = &p2p;
    snprintf(xfer.file_path, sizeof(xfer.file_path), "%s", fsys_path);
    const char *slash = strrchr(fsys_path, '/');
    snprintf(xfer.file_name, sizeof(xfer.file_name), "%s", slash ? slash + 1 : fsys_path);
    xfer.file_len = flen;
    xfer.on_progress = on_progress;
    xfer.progress_user = progress_user;

    char xbuf[220] = {0};
    int trc = cs_serve_transfer(&xfer, xbuf, sizeof(xbuf));
    uint64_t t_st0 = cs_time_us();
    (void)cs_p2p_stop(&p2p);
    cs_session_free(&tls.sess);
    unsigned stop_ms = (unsigned)((cs_time_us() - t_st0) / 1000u);
    if (out) snprintf(out, cap, "%s bo=%u(%d) pw=%u stp=%u", xbuf, bo_ms, ble_retried, pw_ms, stop_ms);
    return trc;
}

static inline int cs_send_file(const char *fsys_path, char *out, size_t cap)
{
    CsPeer peer;
    int rc = cs_discover_first_peer(&peer);
    if (rc != 0) {
        if (out) snprintf(out, cap, "err=ble_scan(%d)", rc);
        return -2;
    }
    return cs_send_file_to_peer(&peer, fsys_path, NULL, NULL, out, cap);
}

#endif
